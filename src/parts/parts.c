/* Copyright (C) 2019 Nunuhara Cabbage <nunuhara@haniwa.technology>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#include <assert.h>
#include <math.h>
#include <cglm/cglm.h>

#include "system4.h"
#include "system4/cg.h"
#include "system4/hashtable.h"
#include "system4/string.h"

#include "asset_manager.h"
#include "audio.h"
#include "movie.h"
#include "vm/page.h"
#include "xsystem4.h"
#include "sact.h"
#include "sprite.h"
#include "parts.h"
#include "parts_internal.h"
#include "perf_trace.h"
#include "reign.h"

struct parts_list parts_list = TAILQ_HEAD_INITIALIZER(parts_list);
static struct parts_list dirty_list = TAILQ_HEAD_INITIALIZER(dirty_list);
static struct hash_table *parts_table = NULL;
static Point root_pos = { 0, 0 };

struct parts_controller_stack ctrl_stack;
bool parts_multi_controller;

static void ctrl_stack_init(void);
static void ctrl_root_attach(struct parts *parts);

#define PARTS_PARAMS_INITIALIZER (struct parts_params) { \
	.z = 1, \
	.pos = { 0, 0 }, \
	.show = true, \
	.alpha = 255, \
	.scale = { 1.0f, 1.0f }, \
	.rotation = { 0.0f, 0.0f, 0.0f }, \
	.add_color = { 0, 0, 0, 0 }, \
	.multiply_color = { 255, 255, 255, 255 }, \
	.matrix = GLM_MAT4_IDENTITY_INIT \
}

static void parts_update_global_pos(struct parts *parts, const struct parts_params *parent);

static void parts_init(struct parts *parts)
{
	parts->sp.z = 1;
	parts->sp.has_pixel = true;
	parts->sp.has_alpha = true;
	parts->sp.render = parts_sprite_render;
	parts->sp.to_json = parts_sprite_to_json;
	parts->local = PARTS_PARAMS_INITIALIZER;
	parts->global = PARTS_PARAMS_INITIALIZER;
	// The anchor frame of a parts that is never placed (root_pos; v14).
	if (ain->version >= 14)
		parts_update_global_pos(parts, NULL);
	parts->delegate_index = -1;
	parts->want_save = true;
	parts->on_cursor_sound = -1;
	parts->on_click_sound = -1;
	parts->origin_mode = 1;
	parts->pending_parent = -1;
	parts->linked_to = -1;
	parts->linked_from = -1;
	TAILQ_INIT(&parts->children);
	TAILQ_INIT(&parts->motion);
}

static struct parts *parts_alloc(void)
{
	struct parts *parts = xcalloc(1, sizeof(struct parts));
	parts_init(parts);
	return parts;
}

void parts_component_dirty(struct parts *parts)
{
	if (parts->dirty)
		return;
	parts->dirty = true;
	TAILQ_INSERT_TAIL(&dirty_list, parts, dirty_list_entry);
}

static void dirty_list_remove(struct parts *parts)
{
	if (parts->dirty)
		TAILQ_REMOVE(&dirty_list, parts, dirty_list_entry);
}

/*
 * v14: a user component hands its origin mode to its first child when it is
 * updated (parts_do_layout; the original on every frame, 0x4e57d0). Called
 * when the component's mode, its first child or that child's mode changed.
 */
static void parts_user_component_dirty(struct parts *parts)
{
	if (ain->version >= 14 && parts->component_type == 17)
		parts_component_dirty(parts);
}

static int parts_get_sprite_z(struct parts *parts)
{
	if (!parts_multi_controller)
		return parts->global.z;
	// Controllers are drawn in stack order. The system overlay controller
	// is not in the stack and sorts above any in-stack controller.
	int index = parts_controller_index(parts->controller_no);
	return index < 0 ? parts->controller_no : index;
}

static int parts_get_sprite_z2(struct parts *parts)
{
	if (!parts_multi_controller)
		return 0;
	return parts->global.z;
}

static void parts_list_insert(struct parts *parts)
{
	int z = parts_get_sprite_z(parts);
	int z2 = parts_get_sprite_z2(parts);
	parts->sp.z = z;
	parts->sp.z2 = z2;
	struct parts *p;
	PARTS_LIST_FOREACH(p) {
		int pz = parts_get_sprite_z(p);
		int pz2 = parts_get_sprite_z2(p);
		if (pz > z || (pz == z && pz2 > z2)) {
			TAILQ_INSERT_BEFORE(p, parts, parts_list_entry);
			goto done;
		}
	}
	TAILQ_INSERT_TAIL(&parts_list, parts, parts_list_entry);
done:
	parts_engine_dirty();
	scene_register_sprite(&parts->sp);
}

static void parts_list_remove(struct parts *parts)
{
	TAILQ_REMOVE(&parts_list, parts, parts_list_entry);
	scene_unregister_sprite(&parts->sp);
}

void parts_list_resort(struct parts *parts)
{
	// TODO: this could be optimized
	parts_list_remove(parts);
	parts_list_insert(parts);
}

struct parts *parts_try_get(int parts_no)
{
	struct ht_slot *slot = ht_put_int(parts_table, parts_no, NULL);
	if (slot->value)
		return slot->value;
	return NULL;
}

struct parts *parts_get(int parts_no)
{
	struct ht_slot *slot = ht_put_int(parts_table, parts_no, NULL);
	if (slot->value)
		return slot->value;

	struct parts *parts = parts_alloc();
	parts->no = parts_no;
	// A new parts goes to the active controller (v14: to the top one while
	// none is designated, 0x53d1d0).
	parts->controller_no = PE_get_active_controller();
	slot->value = parts;
	parts_list_insert(parts);
	if (ain->version >= 14) {
		// A number of an activity component whose parts went with its
		// controller is written to again: the script still holds the
		// activity and gets a blank parts, as before; say so
		// (CMessageWindow after an erased ADV layer did this silently).
		static unsigned stale_warnings;
		if (stale_warnings < 8 && pe_v14_activity_number_released(parts_no)) {
			stale_warnings++;
			WARNING("stale activity parts %d re-created on controller %d",
					parts_no, parts->controller_no);
		}
		// ... and hangs under the root of its controller (0x53d1d0 ->
		// 0x53afb0).
		ctrl_root_attach(parts);
	}
	return parts;
}

bool parts_exists(int parts_no)
{
	return !!ht_get_int(parts_table, parts_no, NULL);
}

static void parts_state_free(struct parts_state *state)
{
	parts_clear_hit_mask(&state->common);
	switch (state->type) {
	case PARTS_UNINITIALIZED:
	case PARTS_RECT_DETECTION:
	case PARTS_LAYOUT_BOX:
		break;
	case PARTS_CG:
		gfx_delete_texture(&state->common.texture);
		if (state->cg.name)
			free_string(state->cg.name);
		break;
	case PARTS_TEXT:
		parts_text_free(&state->text);
		break;
	case PARTS_ANIMATION:
		for (unsigned i = 0; i < state->anim.nr_frames; i++) {
			gfx_delete_texture(&state->anim.frames[i]);
		}
		free(state->anim.frames);
		if (state->anim.cg_name)
			free_string(state->anim.cg_name);
		break;
	case PARTS_NUMERAL:
		gfx_delete_texture(&state->common.texture);
		if (state->num.cg_name)
			free_string(state->num.cg_name);
		break;
	case PARTS_HGAUGE:
	case PARTS_VGAUGE:
		gfx_delete_texture(&state->common.texture);
		gfx_delete_texture(&state->gauge.cg);
		if (state->gauge.cg_name) free_string(state->gauge.cg_name);
		break;
	case PARTS_CONSTRUCTION_PROCESS:
		gfx_delete_texture(&state->common.texture);
		parts_clear_construction_process(&state->cproc);
		break;
	case PARTS_FLASH:
		parts_flash_free(&state->flash);
		break;
	case PARTS_FLAT:
		parts_flat_free(&state->flat);
		break;
	case PARTS_MOVIE:
		if (state->movie.mc)
			movie_free(state->movie.mc);
		if (state->movie.sprite_no >= 0) {
			// The texture is owned by the SACT sprite.
			state->common.texture.handle = 0;
			sact_SP_Delete(state->movie.sprite_no);
		} else {
			gfx_delete_texture(&state->common.texture);
		}
		break;
	case PARTS_3DLAYER:
		state->common.texture.handle = 0;
		if (state->layer3d.plugin >= 0)
			ReignEngine_ReleasePlugin(state->layer3d.plugin);
		if (state->layer3d.sprite_no >= 0)
			sact_SP_Delete(state->layer3d.sprite_no);
		break;
	}
	memset(state, 0, sizeof(struct parts_state));
}

static struct text_style default_text_style = {
	.face = FONT_GOTHIC,
	.size = 16.0f,
	.bold_width = 0.0f,
	.weight = FW_NORMAL,
	.edge_left = 0.0f,
	.edge_up = 0.0f,
	.edge_right = 0.0f,
	.edge_down = 0.0f,
	.color = { .r = 255, .g = 255, .b = 255, .a = 255 },
	.edge_color = { .r = 0, .g = 0, .b = 0, .a = 255 },
	.scale_x = 1.0f,
	.space_scale_x = 1.0f,
	.font_spacing = 0.0f,
	.font_size = NULL
};

void parts_state_reset(struct parts_state *state, enum parts_type type)
{
	parts_state_free(state);
	state->type = type;
	switch (type) {
	case PARTS_TEXT:
		state->text.ts = default_text_style;
		break;
	case PARTS_NUMERAL:
		// v14 (0x5b3e80): 表示タイプ 0 with no ＣＧ名, the number 0, 桁數 0,
		// ゼロパディング on, and the default font (0x69f1d0: type 0, size
		// 16, white, no 太さ, no 縁取り).
		state->num.length = ain->version >= 14 ? 0 : 1;
		state->num.font_no = -1;
		state->num.zero_pad = true;
		state->num.font = default_text_style;
		break;
	case PARTS_CONSTRUCTION_PROCESS:
		TAILQ_INIT(&state->cproc.ops);
		break;
	case PARTS_HGAUGE:
	case PARTS_VGAUGE:
		state->gauge.cg_no = -1;
		state->gauge.rate = 0.0f;
		if (ain->version >= 14) {
			state->gauge.numerator = state->gauge.denominator = 100.0f;
			state->gauge.rate = 1.0f;
		}
		break;
	case PARTS_3DLAYER:
		state->layer3d.plugin = -1;
		state->layer3d.sprite_no = -1;
		break;
	case PARTS_UNINITIALIZED:
	case PARTS_CG:
	case PARTS_ANIMATION:
	case PARTS_FLASH:
	case PARTS_FLAT:
	case PARTS_RECT_DETECTION:
		break;
	case PARTS_MOVIE:
		state->movie.sprite_no = -1;
		break;
	case PARTS_LAYOUT_BOX:
		state->layout_box.layout_type = PARTS_LAYOUT_VERTICAL;
		state->layout_box.align = 1;
		break;
	}
}

struct parts_cg *parts_get_cg(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_CG) {
		parts_state_reset(&parts->states[state], PARTS_CG);
		// v14 0x5b77f0 (type 0x13): a state that becomes a CG gets a new
		// CG object (0x59c1d0), whose deform (+0x20) is 0; the old one's
		// went with it. (Only v14 reads cg_deform, parts_cg_deform.)
		parts->cg_deform[state] = 0;
	}
	return &parts->states[state].cg;
}

struct parts_text *parts_get_text(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_TEXT) {
		parts_state_reset(&parts->states[state], PARTS_TEXT);
	}
	return &parts->states[state].text;
}

struct parts_animation *parts_get_animation(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_ANIMATION) {
		parts_state_reset(&parts->states[state], PARTS_ANIMATION);
	}
	return &parts->states[state].anim;
}

struct parts_numeral *parts_get_numeral(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_NUMERAL) {
		parts_state_reset(&parts->states[state], PARTS_NUMERAL);
	}
	// v14 0x5b77f0 (type 24): the state of a low-level widget is a 數字部件.
	if (ain->version >= 14 && parts->component_type == 18)
		parts->component_state_type[state] = 24;
	return &parts->states[state].num;
}

struct parts_gauge *parts_get_hgauge(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_HGAUGE) {
		parts_state_reset(&parts->states[state], PARTS_HGAUGE);
	}
	if (ain->version >= 14 && parts->component_type == 18)
		parts->component_state_type[state] = 22;
	return &parts->states[state].gauge;
}

struct parts_gauge *parts_get_vgauge(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_VGAUGE) {
		parts_state_reset(&parts->states[state], PARTS_VGAUGE);
	}
	if (ain->version >= 14 && parts->component_type == 18)
		parts->component_state_type[state] = 23;
	return &parts->states[state].gauge;
}

struct parts_construction_process *parts_get_construction_process(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_CONSTRUCTION_PROCESS) {
		parts_state_reset(&parts->states[state], PARTS_CONSTRUCTION_PROCESS);
	}
	return &parts->states[state].cproc;
}

struct parts_flash *parts_get_flash(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_FLASH) {
		parts_state_reset(&parts->states[state], PARTS_FLASH);
	}
	return &parts->states[state].flash;
}

struct parts_flat *parts_get_flat(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_FLAT) {
		parts_state_reset(&parts->states[state], PARTS_FLAT);
	}
	return &parts->states[state].flat;
}

struct parts_movie *parts_get_movie(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_MOVIE) {
		parts_state_reset(&parts->states[state], PARTS_MOVIE);
	}
	return &parts->states[state].movie;
}

struct parts_layout_box *parts_get_layout_box(struct parts *parts)
{
	if (parts->states[0].type != PARTS_LAYOUT_BOX) {
		parts_state_reset(&parts->states[0], PARTS_LAYOUT_BOX);
	}
	return &parts->states[0].layout_box;
}

struct parts_3dlayer *parts_get_3dlayer(struct parts *parts, int state)
{
	if (parts->states[state].type != PARTS_3DLAYER) {
		parts_state_reset(&parts->states[state], PARTS_3DLAYER);
	}
	return &parts->states[state].layer3d;
}

static Point calculate_offset(int mode, int w, int h)
{
	switch (mode) {
	case 1:  return (Point) {    0, 0    }; // top-left
	case 2:  return (Point) { -w/2, 0    }; // top-center
	case 3:  return (Point) {   -w, 0    }; // top-right
	case 4:  return (Point) {    0, -h/2 }; // middle-left
	case 5:  return (Point) { -w/2, -h/2 }; // middle-center
	case 6:  return (Point) {   -w, -h/2 }; // middle-right
	case 7:  return (Point) {    0, -h   }; // bottom-left
	case 8:  return (Point) { -w/2, -h   }; // bottom-center
	case 9:  return (Point) {   -w, -h   }; // bottom-right
	default: return (Point) { mode, (3*h)/4 }; // why...
	}
}

/*
 * Should be called when:
 *   - position (parts->pos) changes
 *   - width or height changes
 *   - origin mode changes
 */
static void parts_common_recalculate_hitbox(struct parts *parts, struct parts_common *common)
{
	if (ain->version >= 14) {
		for (int i = 0; i < PARTS_NR_STATES; i++) {
			struct parts_state *s = &parts->states[i];
			if (&s->common != common || (s->type != PARTS_HGAUGE && s->type != PARTS_VGAUGE))
				continue;
			Rectangle area;
			parts_v14_gauge_surface(&s->gauge, &area);
			common->w = area.w; common->h = area.h;
			common->origin_offset = calculate_offset(parts->origin_mode, area.w, area.h);
			common->hitbox = (Rectangle) { parts->local.pos.x + common->origin_offset.x,
				parts->local.pos.y + common->origin_offset.y, area.w, area.h };
			return;
		}
	}

	if (common->surface_area.w || common->surface_area.h) {
		common->origin_offset = calculate_offset(parts->origin_mode,
				common->surface_area.w, common->surface_area.h);
		// SDL_IntersectRect leaves x and y alone when either rectangle is
		// empty (e.g. an emptied v14 text, 0x0). They are then the surface
		// area's, as they are when neither is, and as 0x59b760 writes them
		// whatever the content's size: the corner does not move when the
		// content is emptied, nor add up from one call to the next.
		Rectangle r = { 0, 0, common->w, common->h };
		Rectangle hit = { max(0, common->surface_area.x), max(0, common->surface_area.y), 0, 0 };
		SDL_IntersectRect(&r, &common->surface_area, &hit);
		common->origin_offset.x -= common->surface_area.x;
		common->origin_offset.y -= common->surface_area.y;
		hit.x += parts->local.pos.x + common->origin_offset.x;
		hit.y += parts->local.pos.y + common->origin_offset.y;
		common->hitbox = hit;
	} else {
		common->origin_offset = calculate_offset(parts->origin_mode, common->w, common->h);
		common->hitbox = (Rectangle) {
			.x = parts->local.pos.x + common->origin_offset.x,
			.y = parts->local.pos.y + common->origin_offset.y,
			.w = common->w,
			.h = common->h,
		};
	}
}

void parts_recalculate_hitbox(struct parts *parts)
{
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		parts_common_recalculate_hitbox(parts, &parts->states[i].common);
	}
}

/*
 * Where a parts is placed in its parent: its position and, for a child of a
 * v14 free layout box, the box's offset (layoutbox.c). The original adds the
 * two in both places that read the position, the per-frame update (0x53567a,
 * 0x535659) and the transform records (0x537b2f, 0x537b4f), so the offset
 * moves the parts' subtree, its hit box and its upper-left position with it.
 */
Point parts_placed_pos(const struct parts *parts)
{
	return (Point) {
		parts->local.pos.x + parts->layout_offset.x,
		parts->local.pos.y + parts->layout_offset.y
	};
}

/*
 * One level of the transform the original builds for every parts on top of
 * its parent's (0x535260 -> 0x579bb0 -> 0x4e6d80, row vectors):
 *
 *   S(reverse) * T(-pivot) * S(scale) * R * T(pos) * parent
 *
 * (0x5c3ae0 makes S * Ry * Rx * Rz and writes the translation last; the
 * pivot +0xa0/+0xa4 has no setter and is 0.) In column-vector form:
 * parent * T(pos) * Rz * Rx * Ry * S(scale) * S(reverse) (parts_rotate_xy
 * for the X and Y rotations, which give the matrix a depth that the
 * drawing and the hit test project, parts_perspective). A
 * parts' anchor is the matrix applied to the origin, so a child follows its
 * parent's rotation, scale and flips: the fill bar and number under a
 * battle GaugeBase rotated 315 degrees lie along it, and a MapNodeView name
 * under its rotated MainText rectangle is rotated with it. E.g. Tutorial's
 * MoveParent shrinks the scene parents to 0.85 with their whole scene.
 * parent == NULL: a top-level parts, relative to root_pos.
 *
 * v14 only. The engines before it were not read for this, and nothing there
 * was compared with an original: they keep the rule they had, in which a
 * parent's rotation does not reach its children (parts_child_pos).
 */
static void parts_level_transform(const struct parts_params *parent,
		const struct parts_params *local, Point pos, mat4 out)
{
	if (parent) {
		glm_mat4_copy((vec4*)parent->matrix, out);
	} else {
		glm_mat4_identity(out);
		glm_translate(out, (vec3){ root_pos.x, root_pos.y, 0 });
	}
	glm_translate(out, (vec3){ pos.x, pos.y, 0 });
	if (local->rotation.z != 0.0f)
		glm_rotate_z(out, glm_rad(local->rotation.z), out);
	parts_rotate_xy(out, local);
	if (local->scale.x != 1.0f || local->scale.y != 1.0f)
		glm_scale(out, (vec3){ local->scale.x, local->scale.y, 1.0f });
	if (local->reverse_lr || local->reverse_tb)
		glm_scale(out, (vec3){ local->reverse_lr ? -1.0f : 1.0f, local->reverse_tb ? -1.0f : 1.0f, 1.0f });
}

/*
 * v14 SetComponentRotateX / SetComponentRotateY (degrees, stored as they
 * are at +0xe0 / +0xe4 of the native parts by 0x58d7a0 / 0x58d840 and read
 * back by 0x58d980 / 0x58da20). The per-frame update passes them with the Z
 * angle (+0xe8) to 0x579bb0 -> 0x4e6d80 -> 0x5c3ae0, which multiplies the
 * scale by Ry, then Rx, then Rz (D3DX row-vector matrices 0x5c3e70,
 * 0x5c3de0, 0x5c3d60; each angle is the degrees times -pi/180, 0x81338c)
 * in a view space whose y points up (0x5c3ae0 and 0x5c3910 negate the y of
 * a pixel position). In screen pixels, y down and z away from the viewer,
 * that is Rz(z) * Rx(x) * Ry(y) in column vectors with
 *   Rx(x): y' = y cos x - z sin x, z' = y sin x + z cos x
 *   Ry(y): x' = x cos y - z sin y, z' = x sin y + z cos y
 * (the Z rotation keeps the sense it has here). A positive X angle turns the
 * lower edge away from the viewer, a positive Y angle the right edge.
 */
void parts_rotate_xy(mat4 m, const struct parts_params *local)
{
	if (local->rotation.x != 0.0f)
		glm_rotate_x(m, glm_rad(local->rotation.x), m);
	if (local->rotation.y != 0.0f)
		glm_rotate_y(m, -glm_rad(local->rotation.y), m);
}

/* Whether the matrix keeps every point of the z = 0 plane at depth 0 (no X
 * or Y rotation along the chain): then the projection changes nothing. */
bool parts_matrix_is_flat(mat4 m)
{
	return m[0][2] == 0.0f && m[1][2] == 0.0f && m[3][2] == 0.0f;
}

/*
 * The original draws and hit-tests the parts through a perspective camera
 * (0x579970 -> 0x5b93f0, made with the screen size and 30.0; 0x5b9130 builds
 * the projection: cot(15 degrees) on x, the same scale per pixel on y, depth
 * 1.5 z - 15 over w = z, so near 10 and far 30 in view units). A parts is
 * placed on the plane at 20 (0x5b93f0 stores 20, 0x5c3910 adds it to the
 * transformed depth), where a view unit is (view width / 2) / (20 tan 15)
 * pixels. The drawing projects around the centre of the default view:
 * 0x5aac60 hands 0x57aea0 a shift s of half the default view size (set by
 * 0x4e6c30 from SystemService.GetDefaultViewWidth/Height times 0.5), which
 * moves the point by -s before the projection and back by s after it.
 * (The original's hit test, 0x57a6b0 -> 0x5c3910, has no such shift; see
 * parts_projected_box_hit.) In screen pixels, with D = (view width / 2) /
 * tan(15 degrees), a point at depth z is drawn at
 *   centre + (p - centre) * D / (D + z)
 * and the planes z = -D / 2 and z = D / 2 clip it. out is that projection
 * as a matrix on screen pixels: x and y over w = 1 + z / D, and a depth
 * that, after the view transform's z - 1, maps the near plane to -1 and the
 * far one to 1. A point at depth 0 is unchanged.
 */
void parts_perspective(mat4 out)
{
	const float cx = config.view_width / 2.0f, cy = config.view_height / 2.0f;
	const float d = (config.view_width / 2.0f) / tanf(15.0f * (float)M_PI / 180.0f);
	glm_mat4_identity(out);
	out[2][0] = cx / d;
	out[2][1] = cy / d;
	out[2][2] = 3.0f / d;
	out[3][2] = 1.5f;
	out[2][3] = 1.0f / d;
	out[3][3] = 1.0f;
}

/*
 * Whether a box with depth shows its back to the camera. As far as it was
 * read, the original sets no cull mode for the parts' quads (0x46a460 ->
 * the renderer's 0xb8 sets only the blend state), and the renderer's
 * default, mode 2, binds no rasterizer state, so the device culls back
 * faces; only the batched quad drawing (0x5fb760 / 0x6a4080) turns culling
 * off (mode 0) and back to mode 2 (0x6e3d40 binds the states 0x6e90e0
 * made). The battle result's caption shows it: a child turned 180 degrees
 * in Y under a parent that spins three turns is the back of a card, not
 * seen at rest in the original (drawn over the front, mirrored, when it is
 * not culled). How the original keeps a flipped parts (ReverseLR/TB,
 * whose quad winds the other way) visible was not found; here the side is
 * that of the box's own front, the normal (0, 0, -1) of the box frame
 * through the inverse transpose of the matrix, against the eye at
 * (centre, -D) (parts_perspective), so flips and negative scales do not
 * change which side is seen. A degenerate matrix (a scale of 0) is not
 * culled; it draws nothing anyway.
 */
bool parts_box_faces_away(mat4 m)
{
	mat3 a = {
		{ m[0][0], m[0][1], m[0][2] },
		{ m[1][0], m[1][1], m[1][2] },
		{ m[2][0], m[2][1], m[2][2] },
	};
	float det = glm_mat3_det(a);
	if (!isfinite(det) || det == 0.0f)
		return false;
	mat3 inv;
	glm_mat3_inv(a, inv);
	// (inv^T) * (0, 0, -1) is minus the third row of inv.
	vec3 n = { -inv[0][2], -inv[1][2], -inv[2][2] };
	const float d = (config.view_width / 2.0f) / tanf(15.0f * (float)M_PI / 180.0f);
	// The centre of the unit box the quad is drawn from.
	vec3 p = {
		m[0][0] * 0.5f + m[1][0] * 0.5f + m[3][0],
		m[0][1] * 0.5f + m[1][1] * 0.5f + m[3][1],
		m[0][2] * 0.5f + m[1][2] * 0.5f + m[3][2],
	};
	vec3 to_eye = { config.view_width / 2.0f - p[0], config.view_height / 2.0f - p[1], -d - p[2] };
	return glm_vec3_dot(n, to_eye) < 0.0f;
}

/* A point of the screen-pixel space through parts_perspective, divided by w
 * unless w is 0, as 0x5c3910 does for the hit test's corners. */
void parts_project_point(vec4 p, float *sx, float *sy)
{
	mat4 persp;
	parts_perspective(persp);
	vec4 q;
	glm_mat4_mulv(persp, p, q);
	if (q[3] != 0.0f) {
		q[0] /= q[3];
		q[1] /= q[3];
	}
	*sx = q[0];
	*sy = q[1];
}

// The anchor: the transform applied to the origin, rounded to the pixel.
static Point parts_transform_anchor(mat4 m)
{
	return (Point) { (int)lroundf(m[3][0]), (int)lroundf(m[3][1]) };
}

/*
 * Before v14: a child's position relative to its parent's anchor (the
 * parent's global position). The parent's reverse flags mirror it around
 * that anchor and the parent's accumulated scale scales it, each level
 * rounded to the pixel. Rotation does not move the children.
 */
static Point parts_child_pos(const struct parts_params *parent, Point local)
{
	float x = parent->scale.x * local.x, y = parent->scale.y * local.y;
	return (Point) {
		parent->pos.x + (int)lroundf(parent->reverse_lr ? -x : x),
		parent->pos.y + (int)lroundf(parent->reverse_tb ? -y : y)
	};
}

// The parent's accumulated transform (root_pos for a top-level parts); v14.
void parts_parent_transform(struct parts *parts, mat4 out)
{
	if (parts->parent) {
		glm_mat4_copy(parts->parent->global.matrix, out);
	} else {
		glm_mat4_identity(out);
		glm_translate(out, (vec3){ root_pos.x, root_pos.y, 0 });
	}
}

// Where the parts' anchor is on screen, from the parent's current transform.
static Point parts_anchor_pos(struct parts *parts)
{
	if (ain->version < 14) {
		Point anchor = parts_placed_pos(parts);
		if (parts->parent)
			anchor = parts_child_pos(&parts->parent->global, anchor);
		return anchor;
	}
	mat4 m;
	parts_level_transform(parts->parent ? &parts->parent->global : NULL,
			&parts->local, parts_placed_pos(parts), m);
	return parts_transform_anchor(m);
}

// parent == NULL: a top-level parts, relative to root_pos.
static void parts_update_global_pos(struct parts *parts, const struct parts_params *parent)
{
	if (ain->version < 14) {
		Point pos = parts_placed_pos(parts);
		if (parent) {
			parts->global.pos = parts_child_pos(parent, pos);
		} else {
			parts->global.pos = (Point) { root_pos.x + pos.x, root_pos.y + pos.y };
		}
	} else {
		parts_level_transform(parent, &parts->local, parts_placed_pos(parts), parts->global.matrix);
		parts->global.pos = parts_transform_anchor(parts->global.matrix);
	}

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_pos(child, &parts->global);
	}
}

// After a change of this parts' own transform: itself and its subtree.
// Before v14 the parts' own scale and flips do not move its anchor, only
// its children's.
static void parts_update_transform(struct parts *parts)
{
	if (ain->version < 14) {
		struct parts *child;
		PARTS_FOREACH_CHILD(child, parts) {
			parts_update_global_pos(child, &parts->global);
		}
		return;
	}
	parts_update_global_pos(parts, parts->parent ? &parts->parent->global : NULL);
}

static void parts_accumulate_add_color(const struct parts_params *parent, SDL_Color local,
		bool sub_color_mode, struct parts_params *out);

/*
 * The transform and the add colour sum of a parts without a parent, from
 * its local parameters only; neither is saved. After PE_Load (the parent is
 * attached by the update PE_Load ends with, which then recombines the
 * children) and in that update for a top-level parts. Before v14 nothing is
 * derived: the global parameters are saved and loaded as they are.
 */
void parts_load_transform(struct parts *parts)
{
	if (ain->version < 14)
		return;
	parts_level_transform(NULL, &parts->local, parts_placed_pos(parts), parts->global.matrix);
	parts_accumulate_add_color(NULL, parts->local.add_color, parts->sub_color_mode, &parts->global);
}

void parts_set_pos(struct parts *parts, Point pos)
{
	bool moved = parts->local.pos.x != pos.x || parts->local.pos.y != pos.y;
	parts->local.pos.x = pos.x;
	parts->local.pos.y = pos.y;
	parts_recalculate_hitbox(parts);
	parts_update_global_pos(parts, parts->parent ? &parts->parent->global : NULL);
	parts_dirty(parts);
	// v14: a vertical/horizontal box puts its child back, as the original
	// does on every frame the box is shown.
	if (moved)
		parts_layout_size_changed(parts);
}

void parts_set_global_pos(Point pos)
{
	root_pos = pos;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		// v14: the children follow through their parent. (Before v14
		// every parts is placed from the new position, as it was.)
		if (ain->version < 14 || !parts->parent)
			parts_update_global_pos(parts, NULL);
	}
	parts_engine_dirty();
}

/*
 * The hit box on screen. common->hitbox is the box at the parts' own
 * position (local pos + origin offset). The box is placed at the parts'
 * anchor and mirrored around it by the reverse flags of the parts and of all
 * its ancestors (like the original, whose hit test 0x57a6b0 transforms the
 * box corners with the accumulated matrix). Scale and rotation are ignored
 * here, as before (in v14 the anchor itself does follow the ancestors'
 * transform).
 */
Rectangle parts_screen_hitbox(struct parts *parts, struct parts_common *common)
{
	Rectangle box = common->hitbox;
	Point anchor = parts_anchor_pos(parts);
	int rx = box.x - parts->local.pos.x, ry = box.y - parts->local.pos.y;
	if (parts->global.reverse_lr)
		rx = -rx - box.w;
	if (parts->global.reverse_tb)
		ry = -ry - box.h;
	box.x = anchor.x + rx;
	box.y = anchor.y + ry;
	return box;
}

/*
 * The screen position of the box's top-left corner (the texture's first
 * pixel), as Parts_GetPartsUpperLeftPos returns it: the original transforms
 * that corner with the parts' matrix (0x534bb0 -> 0x57b6a0), so under a flip
 * it is mirrored around the anchor like every other point of the box.
 */
static void parts_screen_upper_left_float(struct parts *parts, struct parts_common *common,
		float *x, float *y)
{
	float bx = common->hitbox.x - parts->local.pos.x - common->origin_offset.x;
	float by = common->hitbox.y - parts->local.pos.y - common->origin_offset.y;
	mat4 m;
	parts_box_transform(parts, common, m);
	*x = m[0][0] * bx + m[1][0] * by + m[3][0];
	*y = m[0][1] * bx + m[1][1] * by + m[3][1];
}

Point parts_screen_upper_left(struct parts *parts, struct parts_common *common)
{
	if (ain->version < 14) {
		// As it was: the corner's offset from the anchor, mirrored by the
		// flips and not scaled.
		Point anchor = parts_anchor_pos(parts);
		int rx = common->hitbox.x - parts->local.pos.x, ry = common->hitbox.y - parts->local.pos.y;
		return (Point) {
			anchor.x + (parts->global.reverse_lr ? -rx : rx),
			anchor.y + (parts->global.reverse_tb ? -ry : ry)
		};
	}
	// The corner in the box (0 unless a surface area moves it), through the
	// box transform: the flips mirror it around the anchor, and the scales
	// and rotations above the parts move it as they move the drawing.
	float x, y;
	parts_screen_upper_left_float(parts, common, &x, &y);
	return (Point) { (int)lroundf(x), (int)lroundf(y) };
}

static void parts_update_global_z(struct parts *parts, int parent_z)
{
	parts->global.z = parent_z + parts->local.z;
	parts_list_resort(parts);

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_z(child, parts->global.z);
	}
}

void parts_set_z(struct parts *parts, int z)
{
	if (parts->local.z == z)
		return;

	parts->local.z = z;
	parts_update_global_z(parts, parts->parent ? parts->parent->global.z : 0);
	parts_dirty(parts);
}

/*
 * v14 MessageWindowShowLink (native +0xad): 0x535260 takes the show of a
 * parts' update context as Show && edit show && link && ..., where link is
 * the update's message window show (+0xa1 of the context) when the parts is
 * linked and true otherwise (0x53548e..0x5354d4), and 0x579bb0 ANDs that
 * into its parent's show (0x535752); its children start from the result.
 * So a linked parts and its whole subtree are hidden while the message
 * windows are, for the drawing and for the input, which takes only parts
 * whose context show is set (0x54725d, 0x545f11, 0x547089). The engines
 * before v14 keep the port's own: only the linked parts is not drawn
 * (parts_render).
 */
static bool parts_hidden_by_message_window(struct parts *parts)
{
	return ain->version >= 14 && parts->message_window && !parts_message_window_show;
}

static void parts_update_global_show(struct parts *parts, bool parent_show)
{
	parts->global.show = parent_show && parts->local.show && !parts->edit_hidden
		&& !parts_hidden_by_message_window(parts);

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_show(child, parts->global.show);
	}
}

/* v14 pactex 編輯上表示 = 0: the parts and its subtree are never shown. */
void parts_set_edit_hidden(struct parts *parts, bool hidden)
{
	if (parts->edit_hidden == hidden)
		return;
	parts->edit_hidden = hidden;
	parts_update_global_show(parts, parts->parent ? parts->parent->global.show : true);
	parts_dirty(parts);
	// A layout box skips children hidden this way.
	parts_layout_size_changed(parts);
}

void parts_set_show(struct parts *parts, bool show)
{
	if (parts->local.show == show)
		return;

	parts->local.show = show;
	parts_update_global_show(parts, parts->parent ? parts->parent->global.show : true);
	parts_dirty(parts);
	parts_layout_size_changed(parts);
}

/*
 * v14 MessageWindowEffectLink (native +0xae): 0x535260 multiplies the parts'
 * own alpha by the update's MessageWindowAlphaRate and each component of its
 * multiply colour by the MessageWindowMulColorRate, truncating each
 * (0x5354db..0x5356ea), before 0x579bb0 combines them with its parent's, so
 * its children have them too. Only the v14 binding sets the flag. (A product
 * outside 0..255 is clamped here, where the original passes it on unclamped,
 * 0x5356ac..0x5356ea and 0x579bb0; how such a value is drawn was not read.
 * The script's rates lie within 0 and 1.)
 */
static int parts_effect_linked(int value, bool link, float rate)
{
	return link ? parts_rate_byte((float)value * rate) : value;
}

static void parts_update_global_alpha(struct parts *parts, int parent_alpha)
{
	parts->global.alpha = parent_alpha * (parts_effect_linked(parts->local.alpha,
			parts->message_window_effect_link, parts_message_window_alpha_rate) / 255.0f);

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_alpha(child, parts->global.alpha);
	}
}

void parts_set_alpha(struct parts *parts, int alpha)
{
	parts->local.alpha = max(0, min(255, alpha));
	parts_update_global_alpha(parts, parts->parent ? parts->parent->global.alpha : 255);
	parts_dirty(parts);
}

static void parts_update_global_reverse(struct parts *parts, bool parent_lr, bool parent_tb)
{
	parts->global.reverse_lr = parent_lr != parts->local.reverse_lr;
	parts->global.reverse_tb = parent_tb != parts->local.reverse_tb;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_reverse(child, parts->global.reverse_lr, parts->global.reverse_tb);
	}
}

/*
 * SetComponentReverseLR/TB. In the original each level of the transform
 * starts with S(reverse ? -1 : 1) (0x4e6d80, which also XORs the flags into
 * the accumulated state), so the flags of a parts and its ancestors combine
 * by XOR, the parts' box is mirrored around its anchor, and so are the
 * positions of its children.
 */
void parts_set_reverse(struct parts *parts, bool lr, bool tb)
{
	if (parts->local.reverse_lr == lr && parts->local.reverse_tb == tb)
		return;
	parts->local.reverse_lr = lr;
	parts->local.reverse_tb = tb;
	const struct parts_params *parent = parts->parent ? &parts->parent->global : NULL;
	parts_update_global_reverse(parts, parent && parent->reverse_lr, parent && parent->reverse_tb);
	parts_update_transform(parts);
	parts_dirty(parts);
}

/*
 * The add colour along the parent chain (v14). The original keeps a signed
 * sum: each parts adds its own add colour to the copy of its parent's
 * (0x579bb0 at 0x579c5c..0x579c71, +0x8c..+0x94, no clamp), negated when the
 * parts is in 減算色モード (0x535260 reads the flag at +0xc4 and multiplies
 * the three components by +1 or -1, 0x53544d..0x5356f7). The mode is not
 * inherited, but the negative amount is. Before drawing, 0x5aac60 looks at
 * the sum: with all three components below 1 it is subtracted (0x5b2330
 * negates them, flag at +0x140 of the draw object), otherwise it is added
 * and a negative component counts as 0; each is clamped to 0..255. So
 * MapNodeView's name, in 減算色モード with (0, 0, c), blinks yellow under a
 * parent without add colour, and stays white under a parent that adds more
 * than it subtracts.
 *
 * Multiplying here, from a parent's default (0, 0, 0), left every add
 * colour at 0: PlayerFrameView's pink silhouette (multiply black, add
 * (255, 0, 186)) and MapNodeView's blink never showed. Engines before v14
 * keep that product (their rule was not read).
 */
static void parts_accumulate_add_color(const struct parts_params *parent, SDL_Color local,
		bool sub_color_mode, struct parts_params *out)
{
	if (ain->version < 14) {
		SDL_Color p = parent ? parent->add_color : (SDL_Color){0,0,0,0};
		out->add_color = (SDL_Color) {
			p.r * (local.r / 255.0f),
			p.g * (local.g / 255.0f),
			p.b * (local.b / 255.0f),
			0
		};
		out->add_sum[0] = out->add_color.r;
		out->add_sum[1] = out->add_color.g;
		out->add_sum[2] = out->add_color.b;
		out->add_subtract = false;
		return;
	}
	int sign = sub_color_mode ? -1 : 1;
	int sum[3] = {
		(parent ? parent->add_sum[0] : 0) + sign * local.r,
		(parent ? parent->add_sum[1] : 0) + sign * local.g,
		(parent ? parent->add_sum[2] : 0) + sign * local.b,
	};
	bool subtract = sum[0] < 1 && sum[1] < 1 && sum[2] < 1;
	uint8_t drawn[3];
	for (int i = 0; i < 3; i++) {
		out->add_sum[i] = sum[i];
		int c = subtract ? -sum[i] : sum[i];
		drawn[i] = c < 0 ? 0 : c > 255 ? 255 : c;
	}
	out->add_color = (SDL_Color) { drawn[0], drawn[1], drawn[2], 0 };
	out->add_subtract = subtract;
}

static void parts_update_global_add_color(struct parts *parts, const struct parts_params *parent)
{
	parts_accumulate_add_color(parent, parts->local.add_color, parts->sub_color_mode, &parts->global);

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_add_color(child, &parts->global);
	}
}

void parts_set_add_color(struct parts *parts, SDL_Color color)
{
	parts->local.add_color = color;
	parts_update_global_add_color(parts, parts->parent ? &parts->parent->global : NULL);
	parts_dirty(parts);
}

static void parts_update_global_multiply_color(struct parts *parts, SDL_Color parent_color)
{
	const bool link = parts->message_window_effect_link;
	const float rate = parts_message_window_mul_rate;
	parts->global.multiply_color = (SDL_Color) {
		parent_color.r * (parts_effect_linked(parts->local.multiply_color.r, link, rate) / 255.0f),
		parent_color.g * (parts_effect_linked(parts->local.multiply_color.g, link, rate) / 255.0f),
		parent_color.b * (parts_effect_linked(parts->local.multiply_color.b, link, rate) / 255.0f),
		255
	};

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_multiply_color(child, parts->global.multiply_color);
	}
}

void parts_set_multiply_color(struct parts *parts, SDL_Color color)
{
	parts->local.multiply_color = color;
	parts_update_global_multiply_color(parts, parts->parent ? parts->parent->global.multiply_color
			: (SDL_Color){255,255,255,255});
	parts_dirty(parts);
}

// The alpha and multiply colour of a linked parts and its children again.
static void parts_update_effect_link(struct parts *parts)
{
	struct parts *parent = parts->parent;
	parts_update_global_alpha(parts, parent ? parent->global.alpha : 255);
	parts_update_global_multiply_color(parts, parent ? parent->global.multiply_color
			: (SDL_Color){255,255,255,255});
}

void parts_set_message_window_effect_link(struct parts *parts, bool link)
{
	if (parts->message_window_effect_link == link)
		return;
	parts->message_window_effect_link = link;
	parts_update_effect_link(parts);
	parts_dirty(parts);
}

/*
 * The original puts the two rates in the update context (0x53c490 writes
 * +0xa4 and +0xa8, which are 1.0 in a new context, 0x579350); in their
 * update a message window's background (parts_message_window_background)
 * and the linked parts take them. Here they are those of the last update,
 * which the game passes in every frame, and the linked parts follow them
 * when they change.
 */
float parts_message_window_mul_rate = 1.0f;
float parts_message_window_alpha_rate = 1.0f;

void parts_set_message_window_rates(float mul_color_rate, float alpha_rate)
{
	bool changed = mul_color_rate != parts_message_window_mul_rate
		|| alpha_rate != parts_message_window_alpha_rate;
	parts_message_window_mul_rate = mul_color_rate;
	parts_message_window_alpha_rate = alpha_rate;
	if (!changed)
		return;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (parts->message_window_effect_link)
			parts_update_effect_link(parts);
	}
}

void parts_set_origin_mode(struct parts *parts, int origin_mode)
{
	bool changed = parts->origin_mode != origin_mode;
	parts->origin_mode = origin_mode;
	parts_recalculate_hitbox(parts);
	parts_dirty(parts);
	// v14: a vertical/horizontal box starts from its own origin mode and
	// sets its children's back to its alignment; a free box moves its
	// children by its own; a user component writes its own to its first
	// child.
	if (changed && ain->version >= 14) {
		if (parts->states[0].type == PARTS_LAYOUT_BOX)
			parts_component_dirty(parts);
		parts_layout_size_changed(parts);
		parts_user_component_dirty(parts);
		if (parts->parent && TAILQ_FIRST(&parts->parent->children) == parts)
			parts_user_component_dirty(parts->parent);
	}
}

static void parts_update_global_scale_x(struct parts *parts, float parent_scale_x)
{
	parts->global.scale.x = parent_scale_x * parts->local.scale.x;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_scale_x(child, parts->global.scale.x);
	}
}

void parts_set_scale_x(struct parts *parts, float mag)
{
	parts->local.scale.x = mag;
	parts_recalculate_hitbox(parts);
	parts_update_global_scale_x(parts, parts->parent ? parts->parent->global.scale.x : 1.0f);
	// The children's offsets scale with it (parts_level_transform).
	parts_update_transform(parts);
	parts_dirty(parts);
}

static void parts_update_global_scale_y(struct parts *parts, float parent_scale_y)
{
	parts->global.scale.y = parent_scale_y * parts->local.scale.y;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_scale_y(child, parts->global.scale.y);
	}
}

void parts_set_scale_y(struct parts *parts, float mag)
{
	parts->local.scale.y = mag;
	parts_recalculate_hitbox(parts);
	parts_update_global_scale_y(parts, parts->parent ? parts->parent->global.scale.y : 1.0f);
	// The children's offsets scale with it (parts_level_transform).
	parts_update_transform(parts);
	parts_dirty(parts);
}

static void parts_update_global_rotate_x(struct parts *parts, float parent_rot_x)
{
	parts->global.rotation.x = parent_rot_x + parts->local.rotation.x;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_rotate_x(child, parts->global.rotation.x);
	}
}

void parts_set_rotation_x(struct parts *parts, float rot)
{
	parts->local.rotation.x = rot;
	parts_update_global_rotate_x(parts, parts->parent ? parts->parent->global.rotation.x : 0.0f);
	// v14: the rotation is part of the matrix (parts_rotate_xy) and the
	// children turn with it, as with the Z rotation.
	if (ain->version >= 14)
		parts_update_transform(parts);
	parts_dirty(parts);
}

static void parts_update_global_rotate_y(struct parts *parts, float parent_rot_y)
{
	parts->global.rotation.y = parent_rot_y + parts->local.rotation.y;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_rotate_y(child, parts->global.rotation.y);
	}
}

void parts_set_rotation_y(struct parts *parts, float rot)
{
	parts->local.rotation.y = rot;
	parts_update_global_rotate_y(parts, parts->parent ? parts->parent->global.rotation.y : 0.0f);
	if (ain->version >= 14)
		parts_update_transform(parts);
	parts_dirty(parts);
}

static void parts_update_global_rotate_z(struct parts *parts, float parent_rot_z)
{
	parts->global.rotation.z = parent_rot_z + parts->local.rotation.z;

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_global_rotate_z(child, parts->global.rotation.z);
	}
}

void parts_set_rotation_z(struct parts *parts, float rot)
{
	parts->local.rotation.z = rot;
	parts_update_global_rotate_z(parts, parts->parent ? parts->parent->global.rotation.z : 0.0f);
	// The children turn around this parts' anchor with it (v14; before it
	// a rotation does not move them).
	if (ain->version >= 14)
		parts_update_transform(parts);
	parts_dirty(parts);
}

void parts_set_sub_color_mode(struct parts *parts, bool enable)
{
	if (parts->sub_color_mode == enable)
		return;
	parts->sub_color_mode = enable;
	// Its add colour changes sign in the sum, for the subtree as well.
	parts_update_global_add_color(parts, parts->parent ? &parts->parent->global : NULL);
	parts_dirty(parts);
}

void parts_clear_hit_mask(struct parts_common *common)
{
	free(common->hit_mask);
	common->hit_mask = NULL;
}

void parts_set_dims(struct parts *parts, struct parts_common *common, int w, int h)
{
	bool changed = common->w != w || common->h != h;
	parts_clear_hit_mask(common);
	common->w = w;
	common->h = h;
	parts_common_recalculate_hitbox(parts, common);
	// A layout box sizes its children by their normal state.
	if (changed && common == &parts->states[0].common)
		parts_layout_size_changed(parts);
}

bool _parts_cg_set(struct parts *parts, struct parts_cg *parts_cg, struct cg *cg, int cg_no,
		struct string *name)
{
	if (!cg)
		return false;
	gfx_delete_texture(&parts_cg->common.texture);
	gfx_init_texture_with_cg(&parts_cg->common.texture, cg);
	parts_set_dims(parts, &parts_cg->common, cg->metrics.w, cg->metrics.h);
	parts_cg->no = cg_no;
	if (parts_cg->name)
		free_string(parts_cg->name);
	parts_cg->name = name;
	parts_dirty(parts);
	cg_free(cg);
	return true;
}

bool parts_cg_set_by_index(struct parts *parts, struct parts_cg *cg, int cg_no)
{
	assert(cg_no);
	return _parts_cg_set(parts, cg, asset_cg_load(cg_no), cg_no, NULL);
}

bool parts_cg_set(struct parts *parts, struct parts_cg *parts_cg, struct string *cg_name)
{
	assert(cg_name && *(cg_name->text) != '\0');
	int no;
	struct cg *cg;
	// strncmp: a name can be shorter than the prefix.
	if (!strncmp(cg_name->text, "<save>", 6)) {
		char *path = savedir_path(cg_name->text + 6);
		cg = cg_load_file(path);
		no = 0;
		free(path);
	} else {
		cg = asset_cg_load_by_name(cg_name->text, &no);
	}
	return _parts_cg_set(parts, parts_cg, cg, no, string_dup(cg_name));
}

struct parts_numeral_font *parts_numeral_fonts = NULL;
int parts_nr_numeral_fonts = 0;

void parts_numeral_font_init(struct parts_numeral_font *font)
{
	if (font->type == PARTS_NUMERAL_FONT_SEPARATE) {
		for (int i = 0; i < 12; i++) {
			struct cg *cg = asset_cg_load(font->cg_no + i);
			if (!cg) {
				font->cg[i].handle = 0;
				continue;
			}
			gfx_init_texture_with_cg(&font->cg[i], cg);
			cg_free(cg);
		}
	} else if (font->type == PARTS_NUMERAL_FONT_SEPARATE2) {
		for (int i = 0; i < 12; i++) {
			if (font->width[i] < 0)
				continue;
			struct cg *cg = asset_cg_load(font->width[i]);
			if (!cg) {
				font->cg[i].handle = 0;
				continue;
			}
			gfx_init_texture_with_cg(&font->cg[i], cg);
			cg_free(cg);
		}
	} else if (font->type == PARTS_NUMERAL_FONT_COMBINED) {
		int x = 0;
		Texture t = {0};
		struct cg *cg = asset_cg_load(font->cg_no);
		// A CG that does not load leaves the twelve characters empty.
		if (!cg)
			return;
		gfx_init_texture_with_cg(&t, cg);
		for (int i = 0; i < 12; i++) {
			if (font->width[i] <= 0)
				continue;
			gfx_init_texture_blank(&font->cg[i], font->width[i], t.h);
			gfx_copy_with_alpha_map(&font->cg[i], 0, 0, &t, x, 0, font->width[i], t.h);
			x += font->width[i];
		}
		gfx_delete_texture(&t);
		cg_free(cg);
	}
}

static int parts_load_numeral_font_separate(int cg_no)
{
	// find existing font
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		if (parts_numeral_fonts[i].type == PARTS_NUMERAL_FONT_SEPARATE
				&& parts_numeral_fonts[i].cg_no == cg_no)
			return i;
	}

	// load new font
	int font_no = parts_nr_numeral_fonts++;
	parts_numeral_fonts = xrealloc_array(parts_numeral_fonts, font_no, font_no + 1,
			sizeof(struct parts_numeral_font));
	struct parts_numeral_font *font = &parts_numeral_fonts[font_no];
	font->cg_no = cg_no;
	font->type = PARTS_NUMERAL_FONT_SEPARATE;
	parts_numeral_font_init(font);
	return font_no;
}

static int parts_load_numeral_font_separate_string(struct string *cg_name)
{
	// convert name to CG indices
	int indices[12];
	for (int i = 0; i < 12; i++) {
		struct string *name = string_format(cg_name, (union vm_value){.i = i}, STRFMT_INT);
		if (!asset_exists_by_name(ASSET_CG, name->text, &indices[i])) {
			WARNING("numeral cg doesn't exist: %s", display_sjis0(name->text));
			indices[i] = -1;
		}
		free_string(name);
	}

	// find existing font
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		if (font->type != PARTS_NUMERAL_FONT_SEPARATE2)
			continue;
		bool not_match = false;
		for (int d = 0; d < 12; d++) {
			if (font->width[d] != indices[d]) {
				not_match = true;
				break;
			}
		}
		if (not_match)
			continue;
		return i;
	}

	// load new font
	int font_no = parts_nr_numeral_fonts++;
	parts_numeral_fonts = xrealloc_array(parts_numeral_fonts, font_no, font_no + 1,
			sizeof(struct parts_numeral_font));
	struct parts_numeral_font *font = &parts_numeral_fonts[font_no];
	font->cg_no = indices[0];
	font->type = PARTS_NUMERAL_FONT_SEPARATE2;
	memcpy(font->width, indices, sizeof(int) * 12);
	parts_numeral_font_init(font);
	return font_no;
}

static int parts_load_numeral_font_combined(int cg_no, int w[12])
{
	// find existing font
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		if (font->type != PARTS_NUMERAL_FONT_COMBINED || font->cg_no != cg_no)
			continue;
		for (int i = 0; i < 12; i++) {
			if (w[i] != font->width[i])
				continue;
		}
		return i;
	}

	// load new font
	int font_no = parts_nr_numeral_fonts++;
	parts_numeral_fonts = xrealloc_array(parts_numeral_fonts, font_no, font_no + 1,
			sizeof(struct parts_numeral_font));
	struct parts_numeral_font *font = &parts_numeral_fonts[font_no];
	font->cg_no = cg_no;
	font->type = PARTS_NUMERAL_FONT_COMBINED;
	memcpy(font->width, w, sizeof(int) * 12);
	parts_numeral_font_init(font);
	return font_no;
}

/*
 * A v14 numeral (0x5b3e80) is a row of sprites, one for each character,
 * made anew whenever something it is made from changes (0x5b4df0):
 *
 *   characters (0x5b5230): the digits of |number|, at least one; zeros in
 *       front up to 桁數; with コンマ表示 a comma before every third digit
 *       from the right, the padding included; the minus sign first.
 *   a character's picture: 表示タイプ 0, the CG that ＣＧ名 names when it
 *       is formatted with the character's index (0..9, 10 the minus sign,
 *       11 the comma); 1, its part of the linked CG (幅リスト); 2, the
 *       character drawn with the numeral's font, 全角 or not.
 *   size: the pictures' widths and (characters - 1) 字間隔 (0x5b50d3,
 *       0x5b5164..0x5b5182), and the tallest picture's height (0x5b5133).
 *   shown: the leading zeros, and the commas among them, only with
 *       ゼロパディング; the last character always (0x5b5188..0x5b51e6). A
 *       hidden character keeps its place, so 桁數 right-aligns a number.
 *   placed (0x5b4380): from the left, 字間隔 apart, each at the top.
 *
 * Here the row is one texture. A character that lies over the one before it
 * (字間隔 < 0) is drawn after it, as the sprites are.
 */
#define PARTS_NUMERAL_MAX_CHARS (PARTS_NUMERAL_MAX_LENGTH + 12)

// The characters of the number, the most significant first: 0..9 a digit,
// 10 the minus sign, 11 the comma. shown[i]: the character is drawn.
int parts_numeral_codes(struct parts_numeral *num, uint8_t *codes, bool *shown)
{
	uint8_t rev[PARTS_NUMERAL_MAX_CHARS];
	int nr = 0, digits = 0;
	// The original negates (0x5b5267), which leaves INT_MIN negative and
	// makes its "digits" negative; its magnitude is used here.
	unsigned n = num->num < 0 ? 0u - (unsigned)num->num : (unsigned)num->num;
	int length = min(num->length, PARTS_NUMERAL_MAX_LENGTH);
	do {
		if (num->show_comma && digits && digits % 3 == 0)
			rev[nr++] = 11;
		rev[nr++] = n % 10;
		n /= 10;
		digits++;
	} while (n || digits < length);
	if (num->num < 0)
		rev[nr++] = 10;
	for (int i = 0; i < nr; i++) {
		codes[i] = rev[nr - 1 - i];
		shown[i] = true;
	}
	// A minus sign in front ends this at once: a negative number shows
	// its padding whatever ゼロパディング is.
	for (int i = 0; i < nr && (codes[i] == 0 || codes[i] == 11); i++)
		shown[i] = num->zero_pad;
	shown[nr - 1] = true;
	return nr;
}

// The strings of 0x5b3e80 (+0x38 half-width, +0x158 全角) in the game's
// character set.
static const char *parts_numeral_char(int code, bool full, char buf[3])
{
	if (!full) {
		buf[0] = code < 10 ? '0' + code : code == 10 ? '-' : ',';
		buf[1] = '\0';
	} else if (ain_is_gb18030) {
		buf[0] = '\xa3';
		buf[1] = code < 10 ? '\xb0' + code : code == 10 ? '\xad' : '\xac';
		buf[2] = '\0';
	} else {
		buf[0] = code < 10 ? '\x82' : '\x81';
		buf[1] = code < 10 ? '\x4f' + code : code == 10 ? '\x7c' : '\x43';
		buf[2] = '\0';
	}
	return buf;
}

static int parts_numeral_linked_font(int cg_no, const int w[12])
{
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		if (font->type == PARTS_NUMERAL_FONT_COMBINED && font->cg_no == cg_no
				&& !memcmp(font->width, w, sizeof(font->width)))
			return i;
	}
	int font_no = parts_nr_numeral_fonts++;
	parts_numeral_fonts = xrealloc_array(parts_numeral_fonts, font_no, font_no + 1,
			sizeof(struct parts_numeral_font));
	struct parts_numeral_font *font = &parts_numeral_fonts[font_no];
	font->cg_no = cg_no;
	font->type = PARTS_NUMERAL_FONT_COMBINED;
	memcpy(font->width, w, sizeof(font->width));
	parts_numeral_font_init(font);
	return font_no;
}

// The CG font of a v14 numeral's ＣＧ名 for its 表示タイプ; none (-1) for an
// empty name, a linked CG that does not exist, and a font numeral.
static void parts_numeral_resolve_cg(struct parts_numeral *num)
{
	int no;
	num->font_no = -1;
	if (!num->cg_name || !num->cg_name->size)
		return;
	if (num->show_type == PARTS_NUMERAL_SHOW_CG)
		num->font_no = parts_load_numeral_font_separate_string(num->cg_name);
	else if (num->show_type == PARTS_NUMERAL_SHOW_LINKED_CG
			&& asset_exists_by_name(ASSET_CG, num->cg_name->text, &no))
		num->font_no = parts_numeral_linked_font(no, num->cg_widths);
}

static bool parts_numeral_update_v14(struct parts *parts, struct parts_numeral *num)
{
	uint8_t codes[PARTS_NUMERAL_MAX_CHARS];
	bool shown[PARTS_NUMERAL_MAX_CHARS];
	float cw[PARTS_NUMERAL_MAX_CHARS];
	char buf[3];
	const bool font = num->show_type == PARTS_NUMERAL_SHOW_FONT;
	// The index may come from a save.
	struct parts_numeral_font *cg_font = !font && num->font_no >= 0
			&& num->font_no < parts_nr_numeral_fonts
		? &parts_numeral_fonts[num->font_no] : NULL;
	// Read from a save, which does not say what the numeral is drawn with
	// (load_parts_numeral): nothing to build it from, and building it as
	// a CG numeral with no CG would make it 0 high. It stays as large as
	// it was saved until a setter gives its type.
	if (num->unknown_type && !cg_font)
		return true;
	int nr = parts_numeral_codes(num, codes, shown);
	struct text_style *ts = &num->font;
	// On the CN glyph grid a character's texture is its cell and e on
	// every side, the glyph at (e, e) in it (0x69c290, 0x69c3d0); the
	// numeral is as high as that, size + 2e, not made even as a text's
	// line is. Elsewhere it is the font size and both edges high, and as
	// wide as the text renderer's advances.
	const bool grid = font && gfx_text_cn_gdi();
	int w = 0, h = 0, y = 0;
	if (grid) {
		int size = lroundf(ts->size);
		y = gfx_text_cn_style_edge(ts);
		h = size + 2 * y;
		for (int i = 0; i < nr; i++) {
			cw[i] = gfx_text_cn_width(size, parts_numeral_char(codes[i], num->full_pitch, buf)[0]) + 2 * y;
			w += cw[i];
		}
	} else if (font) {
		float fw = 0;
		for (int i = 0; i < nr; i++)
			fw += gfx_size_text(ts, parts_numeral_char(codes[i], num->full_pitch, buf));
		w = (int)ceilf(fw);
		h = (int)ceilf(ts->size + ts->edge_up + ts->edge_down);
	} else {
		for (int i = 0; i < nr; i++) {
			Texture *ch = cg_font ? &cg_font->cg[codes[i]] : NULL;
			cw[i] = ch && ch->handle ? ch->w : 0;
			w += cw[i];
			if (ch && ch->handle)
				h = max(h, ch->h);
		}
	}
	w += (nr - 1) * num->space;

	gfx_delete_texture(&num->common.texture);
	if (w > 0 && h > 0) {
		gfx_init_texture_rgba(&num->common.texture, w, h, (SDL_Color){0, 0, 0, 0});
		float x = 0;
		if (font) {
			// As a construction CopyText: transparent edge colour first.
			gfx_fill_with_alpha(&num->common.texture, 0, 0, w, h,
					ts->edge_color.r, ts->edge_color.g, ts->edge_color.b, 0);
			ts->font_spacing = 0;
		}
		for (int i = 0; i < nr; i++) {
			float advance = font ? 0 : cw[i];
			if (font && (shown[i] || !grid)) {
				// Off the grid the renderer says how far the next
				// character is, so a hidden one is measured by
				// drawing it where nothing shows.
				advance = gfx_render_textf(&num->common.texture,
						shown[i] ? x : (float)(-4 * w - 4096), y,
						(char*)parts_numeral_char(codes[i], num->full_pitch, buf), ts, false);
			} else if (!font && shown[i] && cw[i] > 0) {
				Texture *ch = &cg_font->cg[codes[i]];
				gfx_copy_with_alpha_map(&num->common.texture, (int)x, 0, ch, 0, 0, ch->w, ch->h);
			}
			if (grid)
				advance = cw[i];
			x += advance + num->space;
		}
	}
	parts_set_dims(parts, &num->common, max(w, 0), max(h, 0));
	parts_dirty(parts);
	return true;
}

bool parts_numeral_update(struct parts *parts, struct parts_numeral *num)
{
	if (ain->version >= 14)
		return parts_numeral_update_v14(parts, num);
	// XXX: don't generate texture if number hasn't been set yet
	if (!num->have_num || num->font_no < 0)
		return true;
	int_least64_t n = num->num;
	bool negative = n < 0;
	if (negative)
		n *= -1;

	// extract digits
	int digits;
	uint8_t d[32];
	for (digits = 0; n; digits++) {
		d[digits] = n % 10;
		n /= 10;
	}

	// encode number as texture indices
	int nr_chars = 0;
	uint8_t chars[32];
	if (negative) {
		chars[nr_chars++] = 10;
	}
	for (int i = 0; i < digits; i++) {
		if (num->show_comma && i > 0 && i % 3 == 0) {
			chars[nr_chars++] = 11;
		}
		chars[nr_chars++] = d[i];
	}

	for (int i = digits; i < num->length; i++) {
		chars[nr_chars++] = 0;
	}

	struct parts_numeral_font *font = &parts_numeral_fonts[num->font_no];

	// determine output dimensions
	int w = 0, h = 0;
	for (int i = nr_chars-1; i >= 0; i--) {
		if (!font->cg[chars[i]].handle)
			continue;
		w += font->cg[chars[i]].w;
		h = max(h, font->cg[chars[i]].h);
	}
	w += (nr_chars-1) * num->space;

	// copy chars to texture
	gfx_delete_texture(&num->common.texture);
	gfx_init_texture_rgba(&num->common.texture, w, h, (SDL_Color){0, 0, 0, 255});

	int x = 0;
	for (int i = nr_chars-1; i>= 0; i--) {
		Texture *ch = &font->cg[chars[i]];
		if (!ch->handle)
			continue;
		gfx_copy_with_alpha_map(&num->common.texture, x, 0, ch, 0, 0, ch->w, ch->h);
		x += ch->w + num->space;
	}

	parts_set_dims(parts, &num->common, w, h);

	parts_dirty(parts);
	return true;

}

bool parts_numeral_set_number(struct parts *parts, struct parts_numeral *num, int n)
{
	num->have_num = true;
	num->num = n;
	return parts_numeral_update(parts, num);
}

/*
 * A hover/press state with nothing to show keeps the state below it. Besides
 * an uninitialized state, that is a CG state without a CG: the v14 pactex
 * gives every low-level ＣＧ部件 three states, and none of the game's 1,759
 * on-cursor states names a CG, while 699 normal states do and others get
 * theirs at run time (SceneTutorial's Image0). The original does not blank
 * those parts under the cursor, so the empty state shows the one below it
 * (inferred; the original's state switch itself was not traced).
 */
static bool parts_state_is_empty(struct parts_state *state)
{
	if (state->type == PARTS_UNINITIALIZED)
		return true;
	return ain->version >= 14 && state->type == PARTS_CG
		&& !state->common.texture.handle && !state->cg.name;
}

void parts_set_state(struct parts *parts, enum parts_state_type state)
{
	if (parts->lock_input_state)
		return;
	while (state > PARTS_STATE_DEFAULT && parts_state_is_empty(&parts->states[state]))
		state--;
	if (parts->state != state) {
		parts->state = state;
		parts_dirty(parts);
	}
}

void parts_set_surface_area(struct parts *parts, struct parts_common *common, int x, int y, int w, int h)
{
	if (x < 0 || y < 0)
		return;
	common->surface_area = (Rectangle) { x, y, w, h };
	parts_common_recalculate_hitbox(parts, common);
	// A layout box limits a text's size to its surface area.
	if (common == &parts->states[0].common)
		parts_layout_size_changed(parts);
}

static bool parts_animation_update(struct parts_animation *anim, int passed_time)
{
	if (passed_time <= 0 || !anim->nr_frames)
		return false;

	const unsigned elapsed = anim->elapsed + passed_time;
	const unsigned frame_diff = elapsed / anim->frame_time;
	const unsigned remainder = elapsed % anim->frame_time;

	if (frame_diff > 0) {
		anim->elapsed = remainder;
		anim->current_frame = (anim->current_frame + frame_diff) % anim->nr_frames;
		anim->common.texture = anim->frames[anim->current_frame];
		return true;
	} else {
		anim->elapsed = elapsed;
		return false;
	}
}

static void parts_update_loop(struct parts *parts, int passed_time)
{
	bool dirty = false;
	switch (parts->states[parts->state].type) {
	case PARTS_ANIMATION:
		dirty = parts_animation_update(&parts->states[parts->state].anim, passed_time);
		break;
	case PARTS_FLASH:
		dirty = parts_flash_update(&parts->states[parts->state].flash, passed_time);
		break;
	case PARTS_FLAT:
		dirty = parts_flat_update(&parts->states[parts->state].flat, passed_time);
		break;
	default:
		break;
	}
	if (dirty)
		parts_dirty(parts);
}

static void parts_update_animation(int passed_time)
{
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		parts_update_loop(parts, passed_time);
	}
}

// Set while parts_release_all empties the list.
static bool releasing_all;

void parts_release(int parts_no)
{
	struct ht_slot *slot = ht_put_int(parts_table, parts_no, NULL);
	if (!slot->value)
		return;

	struct parts *parts = slot->value;
	parts_input_release(parts);
	parts_clear_motion(parts);
	parts_message_window_free(parts->message);
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		parts_state_free(&parts->states[i]);
	}

	// break parent/child relationships
	// v14: a child left behind was placed through the released parts'
	// matrix, and so were its own children. It hangs under its controller's
	// root again, like every parts without a parent, and the update places
	// its subtree from there. The original hangs each child under the root
	// at the top of the released parts' tree (0x53b270 -> 0x53b180, root
	// from 0x534f00); a subtree's controller_no follows its parent
	// (parts_set_controller), so the child's own controller gives the same
	// root. Not when everything goes, nor when the released parts is that
	// root: its matrix is the one a parts without a parent is placed with,
	// and a root must not be made in passing. (The original also leaves the
	// children alone when the released parts is a root and when the tree has
	// no root at the top; here they then have no parent.)
	const bool replace_children = ain->version >= 14 && !releasing_all
		&& !parts_is_controller_root(parts);
	while (!TAILQ_EMPTY(&parts->children)) {
		struct parts *child = TAILQ_FIRST(&parts->children);
		TAILQ_REMOVE(&parts->children, child, child_list_entry);
		child->parent = NULL;
		if (replace_children) {
			struct parts *root = child->controller_no >= PARTS_CONTROLLER_ID_BASE
				? parts_try_get(child->controller_no) : NULL;
			if (root && root != child && parts_is_controller_root(root)) {
				child->parent = root;
				TAILQ_INSERT_TAIL(&root->children, child, child_list_entry);
			}
			parts_component_dirty(child);
		}
	}
	if (parts->parent) {
		// v14: a layout box above closes the gap.
		parts_layout_size_changed(parts);
		TAILQ_REMOVE(&parts->parent->children, parts, child_list_entry);
		parts_user_component_dirty(parts->parent);
		parts->parent = NULL;
	}

	parts_list_remove(parts);
	dirty_list_remove(parts);
	free(parts->user_component_name);
	free(parts->button_cg_name);
	for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++) {
		if (parts->sound_names[i])
			free_string(parts->sound_names[i]);
	}
	parts_widget_free(parts);
	for (int i = 0; i < parts->nr_uc_data; i++)
		free(parts->uc_data[i]);
	free(parts->uc_data);
	free(parts);
	slot->value = NULL;
	parts_engine_dirty();
}

void parts_release_all(void)
{
	releasing_all = true;
	while (!TAILQ_EMPTY(&parts_list)) {
		struct parts *parts = TAILQ_FIRST(&parts_list);
		parts_release(parts->no);
	}
	releasing_all = false;

	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		for (int i = 0; i < 12; i++) {
			if (font->cg[i].handle)
				gfx_delete_texture(&font->cg[i]);
		}
	}

	free(parts_numeral_fonts);
	parts_numeral_fonts = NULL;
	parts_nr_numeral_fonts = 0;
}

static bool parts_engine_initialized = false;

void PE_enable_multi_controller(void)
{
	if (parts_multi_controller)
		return;
	assert(!parts_engine_initialized);
	parts_multi_controller = true;
}

bool PE_Init(void)
{
	if (parts_engine_initialized)
		return true;
	// XXX: Oyako Rankan doesn't call ChipmunkSpriteEngine.Init
	sact_init(16, CHIPMUNK_SPRITE_ENGINE);
	parts_table = ht_create(1024);
	parts_render_init();
	parts_debug_init();
	ctrl_stack_init();
	parts_reset_input();
	parts_engine_initialized = true;
	return true;
}

void PE_Reset(void)
{
	parts_reset_input();
	PE_ReleaseAllParts();
	PE_ReleaseMessage();
	ctrl_stack_init();
	sact_ModuleFini();
}

static bool parts_has_dirty_parent(struct parts *parts)
{
	for (struct parts *parent = parts->parent; parent; parent = parent->parent) {
		if (parent->dirty)
			return true;
	}
	return false;
}

// pos: where the child is placed in the parent (parts_placed_pos).
static void parts_combine_params(struct parts_params *parent, struct parts_params *child,
		Point pos, bool sub_color_mode, bool effect_link, struct parts_params *out)
{
	const float alpha_rate = parts_message_window_alpha_rate;
	const float mul_rate = parts_message_window_mul_rate;
	out->z = parent->z + child->z;
	if (ain->version < 14) {
		out->pos = parts_child_pos(parent, pos);
	} else {
		parts_level_transform(parent, child, pos, out->matrix);
		out->pos = parts_transform_anchor(out->matrix);
	}
	out->show = parent->show && child->show;
	out->alpha = parent->alpha * (parts_effect_linked(child->alpha, effect_link, alpha_rate) / 255.0f);
	out->scale.x = parent->scale.x * child->scale.x;
	out->scale.y = parent->scale.y * child->scale.y;
	out->rotation.x = parent->rotation.x + child->rotation.x;
	out->rotation.y = parent->rotation.y + child->rotation.y;
	out->rotation.z = parent->rotation.z + child->rotation.z;
	parts_accumulate_add_color(parent, child->add_color, sub_color_mode, out);
	out->multiply_color.r = parent->multiply_color.r
		* (parts_effect_linked(child->multiply_color.r, effect_link, mul_rate) / 255.0f);
	out->multiply_color.g = parent->multiply_color.g
		* (parts_effect_linked(child->multiply_color.g, effect_link, mul_rate) / 255.0f);
	out->multiply_color.b = parent->multiply_color.b
		* (parts_effect_linked(child->multiply_color.b, effect_link, mul_rate) / 255.0f);
	out->reverse_lr = parent->reverse_lr != child->reverse_lr;
	out->reverse_tb = parent->reverse_tb != child->reverse_tb;
}

static void parts_update_component(struct parts *parts)
{
	if (parts->parent) {
		parts_combine_params(&parts->parent->global, &parts->local,
				parts_placed_pos(parts), parts->sub_color_mode,
				parts->message_window_effect_link, &parts->global);
		if (parts->edit_hidden || parts_hidden_by_message_window(parts))
			parts->global.show = false;
	} else {
		parts_load_transform(parts);
	}
	if (parts_get_sprite_z(parts) != parts->sp.z
			|| parts_get_sprite_z2(parts) != parts->sp.z2) {
		parts_list_resort(parts);
	}

	if (parts->dirty) {
		TAILQ_REMOVE(&dirty_list, parts, dirty_list_entry);
		parts->dirty = false;
	}

	parts_do_layout(parts);

	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_update_component(child);
	}
}

void PE_UpdateComponent(possibly_unused int passed_time)
{
	// After loading a save, the game script may compute a negative time delta
	// because it stores an absolute system.GetTime() value in the save data,
	// which is meaningless across process restarts.
	if (passed_time < 0)
		passed_time = 0;
	while (!TAILQ_EMPTY(&dirty_list)) {
		// pop parts object from dirty list
		struct parts *parts = TAILQ_FIRST(&dirty_list);
		TAILQ_REMOVE(&dirty_list, parts, dirty_list_entry);
		parts->dirty = false;

		// update parent
		struct parts *parent;
		if (parts->pending_parent >= 0 && (parent = parts_try_get(parts->pending_parent))) {
			if (parts->parent) {
				TAILQ_REMOVE(&parts->parent->children, parts, child_list_entry);
			}
			parts->parent = parent;
			TAILQ_INSERT_TAIL(&parent->children, parts, child_list_entry);

			// if parent is layout box, mark it dirty so that it can re-layout its children
			if (parent->states[0].type == PARTS_LAYOUT_BOX)
				parts_component_dirty(parent);
			parts_user_component_dirty(parent);
			// v14: also a box above a free box or a user component
			parts_layout_size_changed(parts);
		}
		// TODO: should the child be orphaned if it already has a parent and an invalid
		//       parent no is given?
		parts->pending_parent = -1;

		// don't do anything here if parent is dirty
		if (parts_has_dirty_parent(parts))
			continue;

		// update child params
		parts_update_component(parts);
	}
}

bool parts_message_window_show = true;

/*
 * The message window show of an update (UpdateComponent, UpdateMatrix). The
 * original writes it into the context of every update (0x53c490 -> +0xa1)
 * and takes it into the show of each linked parts' subtree in its walk
 * (parts_hidden_by_message_window); here the subtrees of the linked parts
 * are shown or hidden again when it changes, before the update's input
 * (the original's input, 0x53c64d, runs before its walk, 0x53c67c, so it
 * sees the change one update later). A linked parts below another is
 * shown or hidden again from its parent's show as it is then, and again by
 * the walk of the other's subtree when that is still to come.
 */
void parts_set_message_window_show(bool show)
{
	if (parts_message_window_show == show)
		return;
	parts_message_window_show = show;
	if (ain->version < 14)
		return;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!parts->message_window)
			continue;
		parts_update_global_show(parts, parts->parent ? parts->parent->global.show : true);
		parts_dirty(parts);
	}
}

/* scaled_passed_time is the second time of v14 UpdateComponent: the game's
 * frame time under its timer scale (3 while it skips) and capped at 150 ms
 * where the passed time is capped at 50 (view::detail::CalcPassedTime). */
// The time of the last update that came without a delta (v14).
static struct timespec pe_last_time;

void PE_UpdateScaled(int passed_time, int scaled_passed_time, bool message_window_show)
{
	// v14 (Dohna Dohna): the game computes passed_time with its own
	// CASTimerManager, which yields 0 under xsystem4; without a real
	// delta, motions and loop animations never advance. Fall back to
	// wall-clock time when the game reports no progress.
	if (ain->version >= 14 && passed_time == 0) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (pe_last_time.tv_sec > 0) {
			double delta_ms = (now.tv_sec - pe_last_time.tv_sec) * 1000.0
				+ (now.tv_nsec - pe_last_time.tv_nsec) / 1e6;
			passed_time = (int)delta_ms;
			if (passed_time < 0) passed_time = 0;
			if (passed_time > 100) passed_time = 100;
		}
		pe_last_time = now;
		if (scaled_passed_time == 0)
			scaled_passed_time = passed_time;
	}
	parts_set_message_window_show(message_window_show);
	PE_UpdateComponent(passed_time);
	audio_update();
	parts_update_animation(passed_time);
	parts_message_window_update_times(passed_time, scaled_passed_time);
	PE_UpdateInputState(passed_time);
	// After the input, as the original updates its widgets (0x53c5b0): a
	// scroll bar the input moved reports it in this update, and a check box
	// whose value changed is drawn again.
	parts_scrollbar_update();
	parts_checkbox_update();
	parts_render_update();
}

void PE_Update(int passed_time, bool message_window_show)
{
	PE_UpdateScaled(passed_time, passed_time, message_window_show);
}

void PE_UpdateParts(int passed_time, possibly_unused bool is_skip, bool message_window_show)
{
	parts_set_message_window_show(message_window_show);
	audio_update();
	parts_update_animation(passed_time);
	parts_message_window_update(passed_time);
	parts_render_update();
}

void PE_SetDelegateIndex(int parts_no, int delegate_index)
{
	parts_get(parts_no)->delegate_index = delegate_index;
}

int PE_GetDelegateIndex(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	return parts ? parts->delegate_index : -1;
}

/*
 * The flip a state's texture is drawn and hit-tested with. Before v14: the
 * parts' last SpriteDeform, whatever the state, as it always was here. v14:
 * the state's own, and only while the state is a CG; the original applies
 * it to the CG's surface when the CG is set (0x59c5b0 -> 0x5aa250: 1 ->
 * 0x5aa2d0, 2 -> 0x5aa540), so the other kinds of state are not flipped.
 */
int parts_cg_deform(struct parts *parts, int state)
{
	if (ain->version < 14)
		return parts->sprite_deform;
	if (!parts_state_valid(state) || parts->states[state].type != PARTS_CG)
		return 0;
	return parts->cg_deform[state];
}

/*
 * v14 (0x59c5b0, the setter of the state's CG object): the deform is kept
 * with the CG when the CG is set or cleared (an empty name); a CG that
 * cannot be loaded changes neither.
 */
bool PE_SetPartsCG(int parts_no, struct string *cg_name, int sprite_deform, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	parts->sprite_deform = sprite_deform;
	if (!cg_name || *(cg_name->text) == '\0') {
		parts_state_reset(&parts->states[state], PARTS_CG);
		parts->cg_deform[state] = sprite_deform;
		parts_dirty(parts);
		// A layout box sizes the parts by its normal state, now 0x0.
		if (!state)
			parts_layout_size_changed(parts);
		return true;
	}

	struct parts_cg *cg = parts_get_cg(parts, state);
	if (!parts_cg_set(parts, cg, cg_name))
		return false;
	parts->cg_deform[state] = sprite_deform;
	return true;
}

bool PE_SetPartsCG_by_index(int parts_no, int cg_no, int sprite_deform, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	parts->sprite_deform = sprite_deform;
	if (!cg_no) {
		parts_state_reset(&parts->states[state], PARTS_CG);
		parts_dirty(parts);
		if (!state)
			parts_layout_size_changed(parts);
		return true;
	}

	struct parts_cg *cg = parts_get_cg(parts, state);
	return parts_cg_set_by_index(parts, cg, cg_no);
}

// XXX: Rance Quest
bool PE_SetPartsCG_by_string_index(int parts_no, struct string *cg_name,
		int sprite_deform, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	parts->sprite_deform = sprite_deform;
	if (!cg_name) {
		parts_state_reset(&parts->states[state], PARTS_CG);
		parts_dirty(parts);
		if (!state)
			parts_layout_size_changed(parts);
		return true;
	}

	struct parts_cg *cg = parts_get_cg(parts, state);
	int cg_no = atoi(cg_name->text);
	if (cg_no) {
		if (!parts_cg_set_by_index(parts, cg, atoi(cg_name->text)))
			return false;
		cg->name = string_ref(cg_name);
		return true;
	} else if (!memcmp(cg_name->text, "<save>SaveData\\", 15)) {
		char *path = savedir_path(cg_name->text + 15);
		bool result = _parts_cg_set(parts, cg, cg_load_file(path), 0, string_ref(cg_name));
		free(path);
		return result;
	} else {
		VM_ERROR("Invalid CG name: %s", display_sjis0(cg_name->text));
	}
}

void PE_GetPartsCGName(int parts_no, struct string **cg_name, int state)
{
	if (!parts_state_valid(--state))
		return;
	struct parts_cg *cg = parts_get_cg(parts_get(parts_no), state);
	if (cg->name) {
		if (*cg_name)
			free_string(*cg_name);
		*cg_name = string_dup(cg->name);
	}
}

bool PE_SetPartsCGSurfaceArea(int parts_no, int x, int y, int w, int h, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_cg *cg = parts_get_cg(parts, state);
	parts_set_surface_area(parts, &cg->common, x, y, w, h);
	return true;
}

void PE_GetPartsCGSurfaceArea(int parts_no, int *x, int *y, int *w, int *h, int state)
{
	if (!parts_state_valid(--state))
		return;

	struct parts_cg *cg = parts_get_cg(parts_get(parts_no), state);
	*x = cg->common.surface_area.x;
	*y = cg->common.surface_area.y;
	*w = cg->common.surface_area.w;
	*h = cg->common.surface_area.h;
}

int PE_GetPartsCGNumber(int parts_no, int state)
{
	if (!parts_state_valid(--state)) {
		return false;
	}

	return parts_get_cg(parts_get(parts_no), state)->no;
}

static bool _parts_animation_set_cg(struct parts *parts, struct parts_animation *anim,
		int start_no, int nr_frames, int frame_time,
		struct cg *(*load_cg)(int no, void *data), void *data)
{
	int w = 0, h = 0;
	Texture *frames = xcalloc(nr_frames, sizeof(Texture));
	for (int i = 0; i < nr_frames; i++) {
		struct cg *cg = load_cg(start_no + i, data);
		if (!cg) {
			for (int j = 0; j < i; j++) {
				gfx_delete_texture(&frames[j]);
			}
			free(frames);
			return false;
		}
		gfx_init_texture_with_cg(&frames[i], cg);
		w = max(w, cg->metrics.w);
		h = max(h, cg->metrics.h);
		cg_free(cg);
	}

	parts_set_dims(parts, &anim->common, w, h);
	free(anim->frames);
	anim->start_no = start_no;
	anim->frames = frames;
	anim->nr_frames = nr_frames;
	anim->frame_time = frame_time;
	anim->elapsed = 0;
	anim->current_frame = 0;
	anim->common.texture = frames[0];
	return true;
}

static struct cg *load_loop_cg_by_index(int no, void *_)
{
	return asset_cg_load(no);
}

bool parts_animation_set_cg_by_index(struct parts *parts, struct parts_animation *anim,
		int cg_no, int nr_frames, int frame_time)
{
	return _parts_animation_set_cg(parts, anim, cg_no, nr_frames, frame_time,
			load_loop_cg_by_index, NULL);
}

bool PE_SetLoopCG_by_index(int parts_no, int cg_no, int nr_frames, int frame_time, int state)
{
	if (!parts_state_valid(--state))
		return false;
	if (nr_frames <= 0 || nr_frames > 10000) {
		WARNING("Invalid frame count: %d", nr_frames);
		return false;
	}

	struct parts *parts = parts_get(parts_no);
	struct parts_animation *anim = parts_get_animation(parts, state);
	return parts_animation_set_cg_by_index(parts, anim, cg_no, nr_frames, frame_time);
}

static struct cg *load_loop_cg_by_name(int no, void *data)
{
	int unused_no;
	struct string *cg_name = string_format((struct string*)data, (union vm_value){.i=no}, STRFMT_INT);
	struct cg *cg = asset_cg_load_by_name(cg_name->text, &unused_no);
	free_string(cg_name);
	return cg;
}

bool parts_animation_set_cg(struct parts *parts, struct parts_animation *anim,
		struct string *cg_name, int start_no, int nr_frames, int frame_time)
{
	bool r = _parts_animation_set_cg(parts, anim, start_no, nr_frames, frame_time,
			load_loop_cg_by_name, cg_name);
	if (r) {
		if (anim->cg_name)
			free_string(anim->cg_name);
		anim->cg_name = string_dup(cg_name);
	}
	return r;
}

bool PE_SetLoopCG(int parts_no, struct string *cg_name, int start_no, int nr_frames,
	int frame_time, int state)
{
	if (!parts_state_valid(--state))
		return false;
	if (nr_frames <= 0 || nr_frames > 10000) {
		WARNING("Invalid frame count: %d", nr_frames);
		return false;
	}

	struct parts *parts = parts_get(parts_no);
	struct parts_animation *anim = parts_get_animation(parts, state);
	return parts_animation_set_cg(parts, anim, cg_name, start_no, nr_frames, frame_time);
}

bool PE_SetLoopCGSurfaceArea(int parts_no, int x, int y, int w, int h, int state)
{
	if (!parts_state_valid(--state)) {
		WARNING("Invalid parts state: %d", state);
		return false;
	}

	struct parts *parts = parts_get(parts_no);
	struct parts_animation *anim = parts_get_animation(parts, state);
	parts_set_surface_area(parts, &anim->common, x, y, w, h);
	return true;
}

/* Native 0x59b760 normalizes only for drawing; getters retain the raw
 * surface rectangle. A nonpositive width AND height means the whole CG. */
void parts_v14_gauge_surface(struct parts_gauge *g, Rectangle *out)
{
	Rectangle r = g->common.surface_area;
	if (r.w <= 0 && r.h <= 0) {
		r = (Rectangle) {0, 0, g->cg.w, g->cg.h};
	} else {
		r.x = max(0, r.x); r.y = max(0, r.y);
		r.w = max(0, min(r.w, g->cg.w - r.x));
		r.h = max(0, min(r.h, g->cg.h - r.y));
	}
	*out = r;
}

/* Native H 0x5a7d90 / V 0x5c4020. Return a rectangle relative to the
 * effective surface, used for BOTH geometry and source cropping. */
void parts_v14_gauge_fill_rect(struct parts_gauge *g, bool vertical, Rectangle *out)
{
	Rectangle area;
	parts_v14_gauge_surface(g, &area);
	Rectangle r = {0, 0, area.w, area.h};
	int extent = vertical ? area.h : area.w;
	int pixels = extent;
	if (g->denominator > 0 && g->numerator != g->denominator) {
		float n = fminf(fmaxf(g->numerator, 0), g->denominator);
		float value = extent * n / g->denominator;
		// Keep malformed/non-finite data away from float-to-int UB.
		pixels = !isfinite(value) || value >= extent ? extent : value <= 0 ? 0 : (int)value;
		pixels = max(0, min(pixels, extent));
	}
	if (vertical) {
		r.h = pixels;
		r.y = g->reverse ? 0 : extent - pixels;
	} else {
		r.w = pixels;
		r.x = g->reverse ? extent - pixels : 0;
	}
	*out = r;
}

static void _parts_set_gauge_cg(struct parts *parts, struct parts_gauge *g, struct cg *cg)
{
	if (ain->version >= 14) {
		gfx_delete_texture(&g->cg);
		gfx_delete_texture(&g->common.texture);
		gfx_init_texture_with_cg(&g->common.texture, cg);
		// v14 draws a cropped quad from the original image; no per-frame
		// render-to-texture copy. cg keeps source dimensions, not an alias.
		g->cg.w = cg->metrics.w; g->cg.h = cg->metrics.h;
		parts_set_dims(parts, &g->common, g->cg.w, g->cg.h);
		parts_dirty(parts);
		return;
	}

	gfx_init_texture_with_cg(&g->cg, cg);
	gfx_init_texture_with_cg(&g->common.texture, cg);

	gfx_init_texture_rgba(&g->common.texture, g->cg.w, g->cg.h, (SDL_Color){0,0,0,255});
	gfx_copy_with_alpha_map(&g->common.texture, 0, 0, &g->cg, 0, 0, g->cg.w, g->cg.h);

	parts_set_dims(parts, &g->common, g->cg.w, g->cg.h);

	parts_dirty(parts);
}

bool parts_gauge_set_cg(struct parts *parts, struct parts_gauge *g, struct string *cg_name)
{
	if (ain->version >= 14 && !strcmp(g->cg_name ? g->cg_name->text : "", cg_name->text))
		return true;

	int cg_no;
	struct cg *cg = asset_cg_load_by_name(cg_name->text, &cg_no);
	if (!cg)
		return false;
	_parts_set_gauge_cg(parts, g, cg);
	if (ain->version >= 14) cg_free(cg);
	g->cg_no = cg_no;
	if (ain->version >= 14) {
		if (g->cg_name) free_string(g->cg_name);
		g->cg_name = string_ref(cg_name);
	}
	return true;
}

bool parts_gauge_set_cg_by_index(struct parts *parts, struct parts_gauge *g, int cg_no)
{
	struct cg *cg = asset_cg_load(cg_no);
	if (!cg)
		return false;
	_parts_set_gauge_cg(parts, g, cg);
	if (ain->version >= 14) cg_free(cg);
	g->cg_no = cg_no;
	return true;
}

bool PE_SetHGaugeCG(int parts_no, struct string *cg_name, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_hgauge(parts, state);
	return parts_gauge_set_cg(parts, g, cg_name);
}

bool PE_SetHGaugeCG_by_index(int parts_no, int cg_no, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_hgauge(parts, state);
	return parts_gauge_set_cg_by_index(parts, g, cg_no);
}

bool PE_SetVGaugeCG(int parts_no, struct string *cg_name, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_vgauge(parts, state);
	return parts_gauge_set_cg(parts, g, cg_name);
}

bool PE_SetVGaugeCG_by_index(int parts_no, int cg_no, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_vgauge(parts, state);
	return parts_gauge_set_cg_by_index(parts, g, cg_no);
}

void parts_hgauge_set_rate(struct parts *parts, struct parts_gauge *g, float rate)
{
	if (ain->version >= 14) {
		g->numerator = rate; g->denominator = 1; g->rate = rate;
		parts_dirty(parts);
		return;
	}

	if (!g->common.texture.handle) {
		WARNING("HGauge texture uninitialized");
		return;
	}
	int pixels = rate * g->cg.w;
	gfx_copy_with_alpha_map(&g->common.texture, 0, 0, &g->cg, 0, 0, pixels, g->cg.h);
	gfx_fill_amap(&g->common.texture, pixels, 0, g->cg.w - pixels, g->cg.h, 0);
	parts_dirty(parts);
	g->rate = rate;
}

void parts_vgauge_set_rate(struct parts *parts, struct parts_gauge *g, float rate)
{
	if (ain->version >= 14) {
		g->numerator = rate; g->denominator = 1; g->rate = rate;
		parts_dirty(parts);
		return;
	}

	if (!g->common.texture.handle) {
		WARNING("VGauge texture uninitialized");
		return;
	}
	int pixels = rate * g->cg.h;
	gfx_copy_with_alpha_map(&g->common.texture, 0, pixels, &g->cg, 0, pixels, g->cg.w, g->cg.h - pixels);
	gfx_fill_amap(&g->common.texture, 0, 0, g->cg.w, pixels, 0);
	parts_dirty(parts);
	g->rate = rate;
}

bool PE_SetHGaugeRate(int parts_no, float numerator, float denominator, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_hgauge(parts, state);
	if (ain->version >= 14) {
		g->numerator = numerator; g->denominator = denominator;
		g->rate = denominator > 0 ? numerator / denominator : 1;
		parts_dirty(parts);
	} else {
	parts_hgauge_set_rate(parts, g, numerator/denominator);
	}
	return true;
}

bool PE_SetHGaugeRate_int(int parts_no, int numerator, int denominator, int state)
{
	return PE_SetHGaugeRate(parts_no, numerator, denominator, state);
}

bool PE_SetVGaugeRate(int parts_no, float numerator, float denominator, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_vgauge(parts, state);
	if (ain->version >= 14) {
		g->numerator = numerator; g->denominator = denominator;
		g->rate = denominator > 0 ? numerator / denominator : 1;
		parts_dirty(parts);
	} else {
	parts_vgauge_set_rate(parts, g, (float)numerator/(float)denominator);
	}
	return true;
}

bool PE_SetVGaugeRate_int(int parts_no, int numerator, int denominator, int state)
{
	return PE_SetVGaugeRate(parts_no, numerator, denominator, state);
}

bool PE_SetHGaugeSurfaceArea(int parts_no, int x, int y, int w, int h, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_hgauge(parts, state);
	if (ain->version >= 14) {
		g->common.surface_area = (Rectangle) {x, y, w, h};
		parts_common_recalculate_hitbox(parts, &g->common);
		parts_dirty(parts);
		// The gauge's size is now the area's.
		if (!state)
			parts_layout_size_changed(parts);
	} else {
		parts_set_surface_area(parts, &g->common, x, y, w, h);
	}
	return true;
}

bool PE_SetVGaugeSurfaceArea(int parts_no, int x, int y, int w, int h, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_gauge *g = parts_get_vgauge(parts, state);
	if (ain->version >= 14) {
		g->common.surface_area = (Rectangle) {x, y, w, h};
		parts_common_recalculate_hitbox(parts, &g->common);
		parts_dirty(parts);
		// The gauge's size is now the area's.
		if (!state)
			parts_layout_size_changed(parts);
	} else {
		parts_set_surface_area(parts, &g->common, x, y, w, h);
	}
	return true;
}

/*
 * Numeral setters. In v14 each makes the state a numeral (0x5b77f0 with
 * type 24) and rebuilds the numeral when it changes it; the PartsEngine
 * functions at 0x599270..0x5999a0 look the component up and call
 * 0x567180..0x5679b0.
 */

bool PE_SetNumeralCG(int parts_no, struct string *cg_name, int state)
{
	if (!parts_state_valid(--state))
		return false;
	if (ain->version >= 14) {
		// 0x5b49f0: nothing for the same name on a CG numeral; otherwise
		// the numeral becomes 表示タイプ 0.
		struct parts *parts = parts_get(parts_no);
		struct parts_numeral *n = parts_get_numeral(parts, state);
		if (n->show_type == PARTS_NUMERAL_SHOW_CG && !n->unknown_type
				&& !strcmp(n->cg_name ? n->cg_name->text : "", cg_name->text))
			return true;
		if (n->cg_name)
			free_string(n->cg_name);
		n->cg_name = string_dup(cg_name);
		n->show_type = PARTS_NUMERAL_SHOW_CG;
		n->unknown_type = false;
		parts_numeral_resolve_cg(n);
		return parts_numeral_update(parts, n);
	}
	struct parts_numeral *n = parts_get_numeral(parts_get(parts_no), state);
	n->font_no = parts_load_numeral_font_separate_string(cg_name);
	return true;
}

bool PE_SetNumeralCG_by_index(int parts_no, int cg_no, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts_numeral *n = parts_get_numeral(parts_get(parts_no), state);
	n->font_no = parts_load_numeral_font_separate(cg_no);
	return true;
}

bool PE_SetNumeralLinkedCGNumberWidthWidthList_by_index(int parts_no, int cg_no,
		int w0, int w1, int w2, int w3, int w4, int w5, int w6, int w7, int w8,
		int w9, int w_minus, int w_comma, int state)
{
	if (!parts_state_valid(--state))
		return false;

	// The CG is loaded only to see that it exists (and decodes); the font
	// loads its own.
	struct cg *cg = asset_cg_load(cg_no);
	if (!cg)
		return false;
	cg_free(cg);

	int w[12] = { w0, w1, w2, w3, w4, w5, w6, w7, w8, w9, w_minus, w_comma };
	struct parts_numeral *n = parts_get_numeral(parts_get(parts_no), state);
	n->font_no = parts_load_numeral_font_combined(cg_no, w);
	return true;
}

bool PE_SetNumeralLinkedCGNumberWidthWidthList(int parts_no, struct string *cg_name,
		int w0, int w1, int w2, int w3, int w4, int w5, int w6, int w7, int w8,
		int w9, int w_minus, int w_comma, int state)
{
	if (!parts_state_valid(--state))
		return false;

	int w[12] = { w0, w1, w2, w3, w4, w5, w6, w7, w8, w9, w_minus, w_comma };
	if (ain->version >= 14) {
		// 0x5b4ac0: nothing for the same name and widths on a linked CG
		// numeral; otherwise the numeral becomes 表示タイプ 1. True
		// whether the CG exists or not (0x5992f0).
		struct parts *parts = parts_get(parts_no);
		struct parts_numeral *n = parts_get_numeral(parts, state);
		if (n->show_type == PARTS_NUMERAL_SHOW_LINKED_CG
				&& !strcmp(n->cg_name ? n->cg_name->text : "", cg_name->text)
				&& !memcmp(n->cg_widths, w, sizeof(w)))
			return true;
		if (n->cg_name)
			free_string(n->cg_name);
		n->cg_name = string_dup(cg_name);
		memcpy(n->cg_widths, w, sizeof(w));
		n->show_type = PARTS_NUMERAL_SHOW_LINKED_CG;
		n->unknown_type = false;
		parts_numeral_resolve_cg(n);
		return parts_numeral_update(parts, n);
	}

	// As in the by_index one: the CG only has to exist.
	int no;
	struct cg *cg = asset_cg_load_by_name(cg_name->text, &no);
	if (!cg)
		return false;
	cg_free(cg);

	struct parts_numeral *n = parts_get_numeral(parts_get(parts_no), state);
	n->font_no = parts_load_numeral_font_combined(no, w);
	return true;
}

// 0x5b4b90 (SetNumeralFont): nothing for the same font on a font numeral;
// otherwise the numeral becomes 表示タイプ 2.
bool PE_SetNumeralFont(int parts_no, int type, int size, int r, int g, int b,
		float bold_weight, int edge_r, int edge_g, int edge_b, float edge_weight,
		int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	struct text_style *ts = &num->font;
	if (num->show_type == PARTS_NUMERAL_SHOW_FONT
			&& ts->face == (unsigned)type && ts->size == (float)size
			&& ts->color.r == (uint8_t)r && ts->color.g == (uint8_t)g && ts->color.b == (uint8_t)b
			&& ts->bold_weight == bold_weight
			&& ts->edge_color.r == (uint8_t)edge_r && ts->edge_color.g == (uint8_t)edge_g
			&& ts->edge_color.b == (uint8_t)edge_b
			&& text_style_edge_width(ts) == edge_weight)
		return true;
	// As PE_SetFont keeps a text's.
	ts->face = type;
	ts->size = size;
	ts->color = (SDL_Color) { r, g, b, 255 };
	ts->weight = bold_weight * 1000;
	ts->bold_weight = bold_weight;
	ts->edge_color = (SDL_Color) { edge_r, edge_g, edge_b, 255 };
	text_style_set_edge_width(ts, edge_weight);
	ts->font_size = NULL;
	num->show_type = PARTS_NUMERAL_SHOW_FONT;
	num->unknown_type = false;
	num->font_no = -1;
	return parts_numeral_update(parts, num);
}

// 0x5673a0 (SetNumeralFullPitch)
bool PE_SetNumeralFullPitch(int parts_no, bool full, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (num->full_pitch == full)
		return true;
	num->full_pitch = full;
	return parts_numeral_update(parts, num);
}

// 0x567880 (SetNumeralShowType): a type above 2 is ignored. The CG name
// and the font stay as they are: a numeral made a font numeral this way
// draws with whatever font it has (DamageNumber sets the type first).
bool PE_SetNumeralShowType(int parts_no, int type, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (type < 0 || type > PARTS_NUMERAL_SHOW_FONT
			|| (num->show_type == type && !num->unknown_type))
		return true;
	num->show_type = type;
	num->unknown_type = false;
	parts_numeral_resolve_cg(num);
	return parts_numeral_update(parts, num);
}

// 0x567940 (SetNumeralShowPadding)
bool PE_SetNumeralShowPadding(int parts_no, bool show, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (num->zero_pad == show)
		return true;
	num->zero_pad = show;
	return parts_numeral_update(parts, num);
}

bool PE_SetNumeralNumber(int parts_no, int n, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	// v14 (0x567460) rebuilds the numeral whether the number changed or not.
	struct parts_numeral *numeral = parts_get_numeral(parts, state);
	return parts_numeral_set_number(parts, numeral, n);
}

bool PE_SetNumeralShowComma(int parts_no, bool show_comma, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (num->show_comma == show_comma)
		return true;

	num->show_comma = show_comma;
	parts_numeral_update(parts, num);
	return true;
}

bool PE_SetNumeralSpace(int parts_no, int space, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (num->space == space)
		return true;

	num->space = space;
	parts_numeral_update(parts, num);
	return true;
}

bool PE_SetNumeralLength(int parts_no, int length, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	if (ain->version >= 14) {
		// 0x567690: a length below 0 is 0; the comparison is with the
		// length as given.
		struct parts_numeral *num = parts_get_numeral(parts, state);
		if (num->length == length)
			return true;
		num->length = max(length, 0);
		return parts_numeral_update(parts, num);
	}
	struct parts_numeral *num = parts_get_numeral(parts, state);
	if (num->length == length)
		return true;

	num->length = max(1, length);
	num->have_num = true;
	parts_numeral_update(parts, num);
	return true;
}

bool PE_SetNumeralSurfaceArea(int parts_no, int x, int y, int w, int h, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	if (ain->version >= 14) {
		// 0x567760 keeps the rectangle as it is given; the numeral is
		// not rebuilt.
		struct parts_numeral *n = parts_get_numeral(parts, state);
		n->common.surface_area = (Rectangle) { x, y, w, h };
		parts_common_recalculate_hitbox(parts, &n->common);
		parts_dirty(parts);
		if (!state)
			parts_layout_size_changed(parts);
		return true;
	}
	struct parts_numeral *n = parts_get_numeral(parts, state);
	parts_set_surface_area(parts, &n->common, x, y, w, h);
	return true;
}

void PE_ReleaseParts(int parts_no)
{
	parts_release(parts_no);
}

void PE_ReleaseAllParts(void)
{
	parts_release_all();
}

void PE_ReleaseAllPartsWithoutSystem(void)
{
	// FIXME: what's the difference?
	parts_release_all();
}

void PE_ReleaseAllWithoutSystem(struct page **erase_number_list)
{
	// Release all parts not belonging to the system overlay controller
	struct parts *parts = TAILQ_FIRST(&parts_list);
	while (parts) {
		struct parts *next = TAILQ_NEXT(parts, parts_list_entry);
		if (parts->controller_no != PARTS_CONTROLLER_SYSTEM_OVERLAY) {
			if (!parts_is_controller_root(parts))
				*erase_number_list = array_pushback(*erase_number_list,
						(union vm_value){.i = parts->no}, AIN_ARRAY_INT, -1);
			if (ain->version >= 14)
				pe_v14_activity_parts_released(parts->no);
			parts_release(parts->no);
		}
		parts = next;
	}

	// Drop all normal controllers and add a fresh default one.
	ctrl_stack.nr_controllers = 0;
	PE_AddController(-1);
}

void PE_SetPos(int parts_no, int x, int y)
{
	parts_set_pos(parts_get(parts_no), (Point){ x, y });
}

void PE_SetZ(int parts_no, int z)
{
	parts_set_z(parts_get(parts_no), z);
}

void PE_SetShow(int parts_no, bool show)
{
	parts_set_show(parts_get(parts_no), show);
}

void PE_SetAlpha(int parts_no, int alpha)
{
	parts_set_alpha(parts_get(parts_no), alpha);
}

void PE_SetPartsDrawFilter(int parts_no, int draw_filter)
{
	parts_get(parts_no)->draw_filter = draw_filter;
}

void PE_SetAddColor(int parts_no, int r, int g, int b)
{
	SDL_Color add_color = {
		min(255, max(0, r)),
		min(255, max(0, g)),
		min(255, max(0, b)),
		255
	};
	parts_set_add_color(parts_get(parts_no), add_color);
}

void PE_SetSubColorMode(int parts_no, bool enable)
{
	parts_set_sub_color_mode(parts_get(parts_no), enable);
}

bool PE_IsSubColorMode(int parts_no)
{
	return parts_get(parts_no)->sub_color_mode;
}

void PE_SetMultiplyColor(int parts_no, int r, int g, int b)
{
	SDL_Color multiply_color = {
		min(255, max(0, r)),
		min(255, max(0, g)),
		min(255, max(0, b)),
		255
	};
	parts_set_multiply_color(parts_get(parts_no), multiply_color);
}

int PE_GetPartsX(int parts_no)
{
	return parts_get(parts_no)->local.pos.x;
}

int PE_GetPartsY(int parts_no)
{
	return parts_get(parts_no)->local.pos.y;
}

int PE_GetPartsWidth(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return 0;
	return parts_get(parts_no)->states[state].common.w;
}

int PE_GetPartsHeight(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return 0;
	return parts_get(parts_no)->states[state].common.h;
}

void PE_GetPartsSize(int parts_no, int *width, int *height, int state)
{
	if (!width || !height)
		return;
	if (!parts_state_valid(--state)) {
		*width = 0;
		*height = 0;
		return;
	}
	struct parts *parts = parts_get(parts_no);
	*width = parts->states[state].common.w;
	*height = parts->states[state].common.h;
}

/*
 * v14 Parts_GetPartsCGDeform (0x585b89 -> 0x598120 -> 0x565540): the deform
 * of the state's CG object. The parts comes from the lookup SetPartsCG
 * (0x598070) takes as well, 0x53e510: a number of 0 or less has none
 * (0x539c80) and reads 0; any other number gets its parts made when it has
 * none (0x53a0b0 -> 0x578ee0 -> 0x578cb0). Like 0x565400, 0x565540 then
 * makes the state a CG (0x5b77f0 with type 0x13): a state of another type
 * is replaced by a new CG object (0x59c1d0), whose deform (+0x20) is 0, so
 * it reads 0 and is an empty CG afterwards; a CG state reads its own. (The
 * lookup also makes the parts' widget a 低等級部件, 0x5373b0; the component
 * type is left as it is here, as for the other getters.) The script's
 * CCGParts reads it for ReverseLR (== 1) and ReverseTB (== 2), and
 * CGName::set passes both back to SetPartsCG, so a CG that the pactex (変形)
 * or the script flipped stays flipped when the script changes the picture.
 * Engines before v14 read 0, as they always did here.
 */
int PE_GetPartsCGDeform(int parts_no, int state)
{
	if (ain->version < 14 || parts_no <= 0 || !parts_state_valid(--state))
		return 0;
	struct parts *parts = parts_get(parts_no);
	if (parts->states[state].type != PARTS_CG) {
		parts_get_cg(parts, state);
		parts_dirty(parts);
		// A layout box sizes the parts by its normal state, now 0x0.
		if (!state)
			parts_layout_size_changed(parts);
	}
	return parts->cg_deform[state];
}

/* v14 0x58bf80 / 0x58c020 / 0x58c0e0 -> 0x534bb0: retain float precision,
 * and write X before Y (the outputs may alias).
 * The component comes from the get-or-create lookup, as for the setters
 * (0x540250 -> 0x53a0b0 -> 0x578ee0, where an empty cell gets a default
 * component, 0x578f24 -> 0x578cb0): only a number of 0 or less has none
 * (0x539cb0), and then nothing is written. The lookup precedes the state
 * (0x58bfb4, 0x58bfda), so a missing component is made whatever the state.
 * A state outside this port's three writes nothing. Natively the state goes
 * unchecked to the content (0x534be8, vtable +0x20), and a low-level widget
 * indexes its four state cells with it (0x5b7cb0; cells 0..3, 0x5b730c): the
 * script's EPartsState Disable (4) reads past them there. Other widget
 * kinds were not read.
 * The old integer API below deliberately keeps its existing semantics. */
bool PE_GetPartsUpperLeftPosF(int parts_no, int state, float *x, float *y)
{
	if (parts_no <= 0)
		return false;
	struct parts *parts = parts_get(parts_no);
	if (state < 1 || state > PARTS_NR_STATES)
		return false;
	float px, py;
	parts_screen_upper_left_float(parts, &parts->states[state - 1].common, &px, &py);
	if (x) *x = px;
	if (y) *y = py;
	return true;
}

int PE_GetPartsUpperLeftPosX(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return 0;
	struct parts *parts = parts_get(parts_no);
	return parts_screen_upper_left(parts, &parts->states[state].common).x;
}

int PE_GetPartsUpperLeftPosY(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return 0;
	struct parts *parts = parts_get(parts_no);
	return parts_screen_upper_left(parts, &parts->states[state].common).y;
}

int PE_GetPartsZ(int parts_no)
{
	return parts_get(parts_no)->local.z;
}

bool PE_GetPartsShow(int parts_no)
{
	return parts_get(parts_no)->local.show;
}

int PE_GetPartsAlpha(int parts_no)
{
	return parts_get(parts_no)->local.alpha;
}

int PE_GetPartsDrawFilter(int parts_no)
{
	return parts_get(parts_no)->draw_filter;
}

void PE_GetAddColor(int parts_no, int *r, int *g, int *b)
{
	struct parts *parts = parts_get(parts_no);
	*r = parts->local.add_color.r;
	*g = parts->local.add_color.g;
	*b = parts->local.add_color.b;
}

void PE_GetMultiplyColor(int parts_no, int *r, int *g, int *b)
{
	struct parts *parts = parts_get(parts_no);
	*r = parts->local.multiply_color.r;
	*g = parts->local.multiply_color.g;
	*b = parts->local.multiply_color.b;
}

void PE_SetPartsOriginPosMode(int parts_no, int origin_pos_mode)
{
	struct parts *parts = parts_get(parts_no);
	parts_set_origin_mode(parts, origin_pos_mode);
	parts_dirty(parts);
}

int PE_GetPartsOriginPosMode(int parts_no)
{
	return parts_get(parts_no)->origin_mode;
}

static bool parts_is_ancestor(struct parts *ancestor, struct parts *parts)
{
	for (struct parts *p = parts; p; p = p->parent) {
		if (p == ancestor)
			return true;
	}
	return false;
}

/* v14: a parts belongs to the controller whose root its tree hangs on. The
 * original keeps no other record (0x53afb0 only moves the parts from one
 * child list to another; RemoveController collects a controller's parts from
 * its root's subtree, 0x5386c0). Here controller_no says it, so a subtree
 * that moves under a parts of another controller takes that controller's
 * number and its place in the drawing order. */
static void parts_set_controller(struct parts *parts, int controller_no)
{
	if (parts->controller_no != controller_no) {
		parts->controller_no = controller_no;
		parts_list_resort(parts);
	}
	struct parts *child;
	PARTS_FOREACH_CHILD(child, parts) {
		parts_set_controller(child, controller_no);
	}
}

/* v14: the native setter (0x58f060 -> 0x58f310 -> 0x550d90) links the child
 * immediately and 0 puts it back under its controller's root (0x53ab60); an
 * unknown parent is ignored.
 * AIN walks the tree with NumofChild/GetChild in the same call, e.g.
 * activity::detail::CallUserComponentEventWithChild right after ReadFile. */
static void parts_set_parent_now(struct parts *parts, int parent_parts_no)
{
	// A controller's root stays where it is (0x53b018 for a parent,
	// 0x53ab93 for 0).
	if (parts_is_controller_root(parts))
		return;
	struct parts *parent = NULL;
	if (parent_parts_no != 0) {
		parent = parts_try_get(parent_parts_no);
		if (!parent || parts_is_ancestor(parts, parent))
			return;
	} else {
		// 0: under the root at the top of the parts' parent chain
		// (0x53ab60 -> 0x534f00). A tree without one (the system
		// overlay's, which has no root here) leaves the parts without a
		// parent.
		struct parts *top = parts;
		while (top->parent)
			top = top->parent;
		parent = parts_is_controller_root(top) ? top
			: parts_controller_root(parts->controller_no);
	}
	parts->pending_parent = -1;
	if (parts->parent == parent)
		return;
	if (parts->parent) {
		struct parts *old = parts->parent;
		// Before leaving: the boxes above the old parent lose its size.
		parts_layout_size_changed(parts);
		TAILQ_REMOVE(&old->children, parts, child_list_entry);
		if (old->states[0].type == PARTS_LAYOUT_BOX)
			parts_component_dirty(old);
		parts_user_component_dirty(old);
	}
	parts->parent = parent;
	if (parent) {
		if (ain->version >= 14 && parent->controller_no != parts->controller_no) {
			static unsigned traced;
			if (getenv("XSYS4_STAGE2_TRACE") && traced++ < 60)
				WARNING("S2 layer-root reparent: parts %d (controller %d) under %d (controller %d)",
					parts->no, parts->controller_no, parent->no, parent->controller_no);
			parts_set_controller(parts, parent->controller_no);
		}
		TAILQ_INSERT_TAIL(&parent->children, parts, child_list_entry);
		if (parent->states[0].type == PARTS_LAYOUT_BOX)
			parts_component_dirty(parent);
		parts_user_component_dirty(parent);
		// E.g. a user component's content root (the component's size).
		parts_layout_size_changed(parts);
	}
	parts_component_dirty(parts);
}

void PE_SetParentPartsNumber(int parts_no, int parent_parts_no)
{
	struct parts *parts = parts_get(parts_no);
	if (ain->version >= 14) {
		parts_set_parent_now(parts, parent_parts_no);
		return;
	}
	parts->pending_parent = parent_parts_no;
	parts_component_dirty(parts);
}

int PE_GetParentPartsNumber(int parts_no)
{
	struct parts *parts = parts_get(parts_no);
	if (parts->parent)
		return parts->parent->no;
	return -1;
}

/*
 * ClearChild (v14 case 170 -> 0x58f270 -> 0x53b270): each child of the parts
 * goes under the controller's root, as Parts_SetParentPartsNumber(child, 0)
 * puts it there, in their order. Nothing for a missing parts or a
 * controller's root (0x53b180 checks +0x234).
 */
void PE_ClearChild(int parts_no)
{
	if (ain->version < 14)
		return;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts || parts_is_controller_root(parts))
		return;
	while (!TAILQ_EMPTY(&parts->children))
		parts_set_parent_now(TAILQ_FIRST(&parts->children), 0);
}

/*
 * InsertChild (v14 case 172 -> 0x58f3c0 -> 0x53b110): the child leaves its
 * parent, which can be this parts, and becomes this parts' child number
 * `index`; an index below 0 is 0 and one past the end is the end. As for
 * AddChild (0x53afb0), nothing happens unless both parts exist, nor for a
 * controller's root as the child or a child this parts is or is under.
 */
void PE_InsertChild(int parts_no, int index, int child_no)
{
	if (ain->version < 14)
		return;
	struct parts *parts = parts_try_get(parts_no);
	struct parts *child = parts_try_get(child_no);
	if (!parts || !child)
		return;
	parts_set_parent_now(child, parts_no);
	if (child->parent != parts)
		return;
	TAILQ_REMOVE(&parts->children, child, child_list_entry);
	struct parts *next = TAILQ_FIRST(&parts->children);
	for (int i = 0; next && i < index; i++)
		next = TAILQ_NEXT(next, child_list_entry);
	if (next)
		TAILQ_INSERT_BEFORE(next, child, child_list_entry);
	else
		TAILQ_INSERT_TAIL(&parts->children, child, child_list_entry);
	// The order places a box's children, and a user component's first child
	// takes its origin mode.
	if (parts->states[0].type == PARTS_LAYOUT_BOX)
		parts_component_dirty(parts);
	parts_user_component_dirty(parts);
}

bool PE_SetPartsGroupNumber(possibly_unused int PartsNumber, possibly_unused int GroupNumber)
{
	UNIMPLEMENTED("(%d, %d)", PartsNumber, GroupNumber);
	return true;
}

/* v14 SetComponentMessageWindowShowLink (native case 105 -> 0x58ca00) writes
 * +0xad, which the next update takes into the show of the parts' subtree
 * (parts_hidden_by_message_window); here the subtree is shown or hidden
 * again at once. */
void PE_SetPartsMessageWindowShowLink(possibly_unused int parts_no, bool message_window_show_link)
{
	struct parts *parts = parts_get(parts_no);
	if (parts->message_window == message_window_show_link)
		return;
	parts->message_window = message_window_show_link;
	if (ain->version >= 14) {
		parts_update_global_show(parts, parts->parent ? parts->parent->global.show : true);
		parts_dirty(parts);
	}
}

bool PE_GetPartsMessageWindowShowLink(int parts_no)
{
	return parts_get(parts_no)->message_window;
}

void PE_SetPartsMagX(int parts_no, float scale_x)
{
	struct parts *parts = parts_get(parts_no);
	parts_set_scale_x(parts, scale_x);
}

float PE_GetPartsMagX(int parts_no)
{
	return parts_get(parts_no)->local.scale.x;
}

void PE_SetPartsMagY(int parts_no, float scale_y)
{
	struct parts *parts = parts_get(parts_no);
	parts_set_scale_y(parts, scale_y);
}

float PE_GetPartsMagY(int parts_no)
{
	return parts_get(parts_no)->local.scale.y;
}

// v14 draws them (parts_rotate_xy); the engines before it store them only.
void PE_SetPartsRotateX(int parts_no, float rot_x)
{
	if (ain->version < 14)
		UNIMPLEMENTED("(%d, %f)", parts_no, rot_x);
	parts_set_rotation_x(parts_get(parts_no), rot_x);
}

void PE_SetPartsRotateY(int parts_no, float rot_y)
{
	if (ain->version < 14)
		UNIMPLEMENTED("(%d, %f)", parts_no, rot_y);
	parts_set_rotation_y(parts_get(parts_no), rot_y);
}

// GetComponentRotateX / Y: the stored degrees (0x58d980 / 0x58da20).
float PE_GetPartsRotateX(int parts_no)
{
	return parts_get(parts_no)->local.rotation.x;
}

float PE_GetPartsRotateY(int parts_no)
{
	return parts_get(parts_no)->local.rotation.y;
}

void PE_SetPartsRotateZ(int parts_no, float rot_z)
{
	parts_set_rotation_z(parts_get(parts_no), rot_z);
}

float PE_GetPartsRotateZ(int parts_no)
{
	return parts_get(parts_no)->local.rotation.z;
}

void PE_SetPartsAlphaClipperPartsNumber(int parts_no, int alpha_clipper_parts_no)
{
	struct parts *parts = parts_get(parts_no);
	parts->alpha_clipper_parts_no = alpha_clipper_parts_no;
	parts_dirty(parts);
}

void PE_SetPartsPixelDecide(int parts_no, bool pixel_decide)
{
	parts_get(parts_no)->pixel_hittest = pixel_decide;
}

bool PE_SetThumbnailReductionSize(int reduction_size)
{
	UNIMPLEMENTED("(%d)", reduction_size);
	return true;
}

bool PE_SetThumbnailMode(bool mode)
{
	UNIMPLEMENTED("(%s)", mode ? "true" : "false");
	return true;
}

bool PE_save_thumbnail(struct string *filename, int reduction_factor)
{
	if (reduction_factor < 1)
		reduction_factor = 1;
	// The whole picture (GPU downscale, read back, QNT file) goes to the
	// opt-in diagnostics as one file write (perf_trace.h).
	uint64_t perf_start = perf_trace_on() ? perf_trace_now() : 0;

	Texture *src = gfx_main_surface();
	int w = src->w / reduction_factor;
	int h = src->h / reduction_factor;

	// Downscale by repeatedly halving until we are within a factor of two of
	// the target size, then do the final stretch. This avoids the aliasing
	// that a single bilinear minification would otherwise produce.
	Texture tmp, *cur = src;
	bool have_tmp = false;
	while (cur->w / 2 > w && cur->h / 2 > h) {
		Texture next;
		gfx_init_texture_blank(&next, cur->w / 2, cur->h / 2);
		gfx_copy_stretch_with_alpha_map(&next, 0, 0, next.w, next.h, cur, 0, 0, cur->w, cur->h);
		if (have_tmp)
			gfx_delete_texture(&tmp);
		tmp = next;
		cur = &tmp;
		have_tmp = true;
	}

	Texture dst;
	gfx_init_texture_blank(&dst, w, h);
	gfx_copy_stretch_with_alpha_map(&dst, 0, 0, w, h, cur, 0, 0, cur->w, cur->h);
	if (have_tmp)
		gfx_delete_texture(&tmp);

	char *path = savedir_path(filename->text);
	int r = gfx_save_texture(&dst, path, ALCG_QNT);
	if (perf_start)
		perf_trace_file_write(path, perf_trace_now() - perf_start);
	free(path);
	gfx_delete_texture(&dst);
	return !!r;
}

void PE_SetInputState(int parts_no, int state)
{
	if (!parts_state_valid(--state)) {
		WARNING("invalid input state: %d", state);
		return;
	}
	parts_set_state(parts_get(parts_no), state);
}

int PE_GetInputState(int parts_no)
{
	return parts_get(parts_no)->state + 1;
}

void PE_SetComponentType(int parts_no, int type, int state)
{
	// v14 (Dohna Dohna): component types are a game-level widget taxonomy
	// used by bytecode vtable dispatch via
	// GetComponentType, not a 1:1 mapping onto engine parts states. Store
	// the raw value; the actual parts state is built by the pactex loader
	// and the Create* calls.
	if (ain->version >= 14) {
		struct parts *parts = parts_get(parts_no);
		// Native 0x535e20: the widget already has the type -> nothing
		// (0x536540). A low-level widget (outer type 18) takes a state type
		// (19 and up) into that state (0x5653d0) and stays low-level, so
		// e.g. GetCGDetection's wrapper keeps a detection CG undrawn.
		// Any other type replaces the widget (raw value, state types
		// cleared).
		if (PE_GetComponentType(parts_no, state) == type)
			return;
		if (type > 18 && parts->component_type == 18 && state >= 1 && state <= PARTS_NR_STATES) {
			switch (type) {
			case 19: case 27: parts_get_cg(parts, state - 1); break;
			case 21: parts_get_text(parts, state - 1); break;
			case 22: parts_get_hgauge(parts, state - 1); break;
			case 23: parts_get_vgauge(parts, state - 1); break;
			case 24: parts_get_numeral(parts, state - 1); break;
			case 25:
				if (parts->states[state - 1].type != PARTS_RECT_DETECTION)
					parts_state_reset(&parts->states[state - 1], PARTS_RECT_DETECTION);
				break;
			case 26: parts_get_construction_process(parts, state - 1); break;
			default: break;
			}
			parts->component_state_type[state - 1] = type;
			parts_dirty(parts);
			return;
		}
		const int old_type = parts->component_type;
		parts->component_type = type;
		// A check box, a radio box or a 橫滾動條 that was another widget
		// has its constructor's values (checkbox.c).
		parts_widget_type_changed(parts, old_type);
		// Preserve explicit raw setters over the loader's inferred state types.
		memset(parts->component_state_type, 0, sizeof(parts->component_state_type));
		// A box a script makes (AFL_Parts_CreateLayoutBox ->
		// CLayoutBoxParts@0 -> SetComponentType 8) is the box widget with
		// its constructor's values (vertical, 配置 1; layoutbox.c): it lays
		// out the children AddChild gives it, as a pactex box lays out
		// its own. CBackLogUnitList@Init makes the backlog's lines one.
		if (type == 8)
			parts_get_layout_box(parts);
		parts_user_component_dirty(parts);
		return;
	}
	if (!parts_state_valid(--state))
		return;
	struct parts *parts = parts_get(parts_no);
	enum parts_type pt = PARTS_UNINITIALIZED;
	switch (type) {
	case 8:  pt = PARTS_LAYOUT_BOX; break;
	case 11: pt = PARTS_CG; break;
	case 12: pt = PARTS_ANIMATION; break;
	case 13: pt = PARTS_TEXT; break;
	case 14: pt = PARTS_HGAUGE; break;
	case 15: pt = PARTS_VGAUGE; break;
	case 16: pt = PARTS_NUMERAL; break;
	case 17: pt = PARTS_RECT_DETECTION; break;
	case 18: pt = PARTS_CONSTRUCTION_PROCESS; break;
	case 20: pt = PARTS_FLAT; break;
	case 21: pt = PARTS_3DLAYER; break;
	case 22: pt = PARTS_MOVIE; break;
	default:
		VM_ERROR("unknown component type %d", type);
	}
	if (parts->states[state].type != pt)
		parts_state_reset(&parts->states[state], pt);
}

int PE_GetComponentType(int parts_no, int state)
{
	// v14: recognized low-level pactex states have their own native type.
	// Other widgets retain the raw value stored by PE_SetComponentType.
	// -1 is a valid "no parts" sentinel used by bytecode vtable dispatch.
	if (ain->version >= 14) {
		if (parts_no < 0)
			return -1;
		struct parts *parts = parts_try_get(parts_no);
		if (parts) {
			int native = state >= 1 && state <= PARTS_NR_STATES
				? parts->component_state_type[state - 1] : 0;
			if (native) {
				// A recognized state follows a later CG/text transition.
				switch (parts->states[state - 1].type) {
				case PARTS_TEXT: return 21;
				case PARTS_CG: return native == 21 || native == 22 || native == 23 ? 19 : native;
				case PARTS_NUMERAL: return 24;
				case PARTS_HGAUGE: return 22;
				case PARTS_VGAUGE: return 23;
				default: return native;
				}
			}
			return parts->component_type;
		}
		// Bytecode may probe numbers allocated by GetFreeNumber before
		// the parts entry exists; auto-create so Wrap/IsValid work.
		if (parts_no >= 1000000000)
			return parts_get(parts_no)->component_type;
		return -1;
	}
	if (!parts_state_valid(--state))
		return -1;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts)
		return -1;

	switch (parts->states[state].type) {
	case PARTS_LAYOUT_BOX: return 8;
	case PARTS_UNINITIALIZED:  // defaluts to CG
	case PARTS_CG:
		return 11;
	case PARTS_ANIMATION: return 12;
	case PARTS_TEXT: return 13;
	case PARTS_HGAUGE: return 14;
	case PARTS_VGAUGE: return 15;
	case PARTS_NUMERAL: return 16;
	case PARTS_RECT_DETECTION: return 17;
	case PARTS_CONSTRUCTION_PROCESS: return 18;
	case PARTS_FLAT: return 20;
	case PARTS_3DLAYER: return 21;
	case PARTS_MOVIE: return 22;
	case PARTS_FLASH:
		break;
	}
	VM_ERROR("unsupported component type %d", parts->states[state].type);
}

bool PE_SetPartsRectangleDetectionSize(int parts_no, int w, int h, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts)
		return false;
	if (parts->states[state].type != PARTS_RECT_DETECTION)
		parts_state_reset(&parts->states[state], PARTS_RECT_DETECTION);
	parts_set_dims(parts, &parts->states[state].common, w, h);
	return true;
}

/* v14 button widget CGs: <base>／普通, ／オン, ／ダウン for the three states;
 * a disabled button shows <base>／無効 in all three (native rebuild 0x528870
 * -> 0x529280). The suffixes follow the base name's encoding (GBK ／ is
 * A3 AF, SJIS ／ is 81 5E). A missing disabled CG keeps the enabled CGs;
 * the native falls back to a generated panel there (0x528c80), which is
 * not implemented. A button with a text has it drawn on each state's CG
 * (parts_button_build_text_state, 0x528d80). */
static void parts_button_apply_cg(struct parts *parts)
{
	static const char *const gbk[] = {
		"\xa3\xaf\xc6\xd5\xcd\xa8", "\xa3\xaf\xa5\xaa\xa5\xf3",
		"\xa3\xaf\xa5\xc0\xa5\xa6\xa5\xf3", "\xa3\xaf\x9f\x6f\x84\xbf" };
	static const char *const sjis[] = {
		"\x81\x5e\x92\xca\x8f\xed", "\x81\x5e\x83\x49\x83\x93",
		"\x81\x5e\x83\x5f\x83\x45\x83\x93", "\x81\x5e\x96\xb3\x8c\xf8" };
	const char *base = parts->button_cg_name;
	if (!base)
		return;
	const char *const *suffix = strstr(base, "\xa3\xaf") ? gbk : sjis;
	char name[512];
	bool disabled = false;
	if (parts->button_disabled) {
		snprintf(name, sizeof(name), "%s%s", base, suffix[3]);
		disabled = asset_exists_by_name(ASSET_CG, name, NULL);
	}
	for (int st = 0; st < PARTS_NR_STATES; st++) {
		if (!disabled)
			snprintf(name, sizeof(name), "%s%s", base, suffix[st]);
		if (parts_button_build_text_state(parts, st, name))
			continue;
		struct string *cg = cstr_to_string(name);
		PE_SetPartsCG(parts->no, cg, 0, st + 1);
		free_string(cg);
	}
}

void parts_button_set_cg_name(struct parts *parts, const char *base)
{
	free(parts->button_cg_name);
	parts->button_cg_name = base && base[0] ? xstrdup(base) : NULL;
	parts_button_apply_cg(parts);
}

/* Native 0x53d990: an existing parts becomes a button widget (SetComponentType
 * 0, state 1; no change for a button) and the call acts on that widget. */
static struct parts *parts_button_widget(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	if (parts && ain->version >= 14 && parts->component_type != 0)
		PE_SetComponentType(parts_no, 0, 1);
	return parts;
}

/* SetButtonEnable (case 212 -> 0x590b70): write the flag only when it
 * changes, then rebuild the button's CGs. A missing parts is ignored. */
void PE_SetButtonEnable(int parts_no, bool enable)
{
	struct parts *parts = parts_button_widget(parts_no);
	if (!parts || parts->button_disabled == !enable)
		return;
	parts->button_disabled = !enable;
	parts_button_apply_cg(parts);
}

/* IsButtonEnable (case 213 -> 0x590ba0): the flag; false without a parts. */
bool PE_IsButtonEnable(int parts_no)
{
	struct parts *parts = parts_button_widget(parts_no);
	return parts && !parts->button_disabled;
}

/* Whether a button's text draws anything on its states: an empty one, or
 * one of "\n" only, leaves them the bare CGs (parts_button_build_text_state). */
static bool button_text_draws(const struct parts_button_text *bt)
{
	return bt && bt->text && bt->text[strspn(bt->text, "\n")];
}

static int button_color_byte(int v)
{
	return v < 0 ? 0 : v > 255 ? 255 : v;
}

/*
 * SetButtonText / GetButtonText and SetButtonFontProperty /
 * GetButtonFontProperty (v14): the button's own text and its font, the
 * values the pactex loader sets (pactex_apply_button_text). A change
 * rebuilds the three states from the button's CGs, ／無効 in all three
 * while it is not enabled (parts_button_apply_cg). A call that changes
 * nothing, or a font change while the text draws nothing, leaves the
 * states as they are: the pictures would be the same. A missing parts is
 * ignored; the getters then give the defaults of a button without a text
 * ("", font type 0, size 16, black, no weight and no edge), as they do for
 * a button whose pactex has no text. Engines before v14 keep these calls
 * without effect: Set does nothing, GetButtonText gives "" and
 * GetButtonFontProperty writes nothing.
 *
 * The button's text and font are not in a save: a button read back from
 * one shows the states as saved, and its text and font are the defaults
 * until they are set again.
 */
void PE_SetButtonText(int parts_no, struct string *text)
{
	if (ain->version < 14)
		return;
	struct parts *parts = parts_button_widget(parts_no);
	if (!parts)
		return;
	const char *s = text ? text->text : "";
	const struct parts_button_text *old = parts->button_text;
	if (!strcmp(old && old->text ? old->text : "", s))
		return;
	const bool drew = button_text_draws(old);
	parts_button_text_set(parts, s);
	if (drew || button_text_draws(parts->button_text))
		parts_button_apply_cg(parts);
}

struct string *PE_GetButtonText(int parts_no)
{
	if (ain->version < 14)
		return string_ref(&EMPTY_STRING);
	struct parts *parts = parts_button_widget(parts_no);
	if (!parts || !parts->button_text || !parts->button_text->text)
		return string_ref(&EMPTY_STRING);
	return cstr_to_string(parts->button_text->text);
}

void PE_SetButtonFontProperty(int parts_no, int type, int size, int r, int g, int b,
		float bold_weight, int edge_r, int edge_g, int edge_b, float edge_weight)
{
	if (ain->version < 14)
		return;
	struct parts *parts = parts_button_widget(parts_no);
	if (!parts)
		return;
	const struct parts_widget_font font = {
		.type = type, .size = size,
		.r = button_color_byte(r), .g = button_color_byte(g), .b = button_color_byte(b),
		.bold = bold_weight, .edge = edge_weight,
		.edge_r = button_color_byte(edge_r), .edge_g = button_color_byte(edge_g),
		.edge_b = button_color_byte(edge_b),
	};
	struct parts_button_text *bt = parts_get_button_text(parts);
	const struct parts_widget_font *f = &bt->font;
	if (f->type == font.type && f->size == font.size && f->r == font.r && f->g == font.g
			&& f->b == font.b && f->bold == font.bold && f->edge == font.edge
			&& f->edge_r == font.edge_r && f->edge_g == font.edge_g && f->edge_b == font.edge_b)
		return;
	bt->font = font;
	if (button_text_draws(bt))
		parts_button_apply_cg(parts);
}

void PE_GetButtonFontProperty(int parts_no, int *type, int *size, int *r, int *g, int *b,
		float *bold_weight, int *edge_r, int *edge_g, int *edge_b, float *edge_weight)
{
	if (ain->version < 14)
		return;
	struct parts *parts = parts_button_widget(parts_no);
	const struct parts_widget_font none = { .size = 16 };
	const struct parts_widget_font *f = parts && parts->button_text ? &parts->button_text->font : &none;
	if (type) *type = f->type;
	if (size) *size = f->size;
	if (r) *r = f->r;
	if (g) *g = f->g;
	if (b) *b = f->b;
	if (bold_weight) *bold_weight = f->bold;
	if (edge_r) *edge_r = f->edge_r;
	if (edge_g) *edge_g = f->edge_g;
	if (edge_b) *edge_b = f->edge_b;
	if (edge_weight) *edge_weight = f->edge;
}

const char *parts_uc_data_get(struct parts *parts, const char *key)
{
	for (int i = 0; i + 1 < parts->nr_uc_data; i += 2) {
		if (!strcmp(parts->uc_data[i], key))
			return parts->uc_data[i + 1];
	}
	return NULL;
}

void parts_uc_data_set(struct parts *parts, const char *key, const char *value)
{
	for (int i = 0; i + 1 < parts->nr_uc_data; i += 2) {
		if (!strcmp(parts->uc_data[i], key)) {
			free(parts->uc_data[i + 1]);
			parts->uc_data[i + 1] = xstrdup(value);
			return;
		}
	}
	parts->uc_data = xrealloc_array(parts->uc_data, parts->nr_uc_data,
			parts->nr_uc_data + 2, sizeof(char*));
	parts->uc_data[parts->nr_uc_data++] = xstrdup(key);
	parts->uc_data[parts->nr_uc_data++] = xstrdup(value);
}

bool PE_SetPartsCGDetectionSize(int parts_no, struct string *cg_name, int state)
{
	UNIMPLEMENTED("(%d, %s, %d)", parts_no, display_sjis0(cg_name->text), state);
	return false;
}

// NOTE: per GUIEngine.dll (Rance 01)
#define PARTS_FIRST_FREE_NUMBER 1000001000
static int first_free = PARTS_FIRST_FREE_NUMBER;

int PE_GetFreeNumber(void)
{
	while (PE_IsExist(first_free)) {
		first_free++;
	}
	// XXX: the ID is incremented even if the parts is not created
	return first_free++;
}

// What PE_Reset leaves of the v14 engine, for a restart (system.Reset). The
// original releases the parts manager with everything else (0x4b30f0) and
// builds a new one (0x4b4bf0), so nothing of the old run carries over.
void parts_v14_restart(void)
{
	root_pos = (Point){ 0, 0 };
	parts_set_message_window_show(true);
	first_free = PARTS_FIRST_FREE_NUMBER;
	pe_last_time = (struct timespec){0};
	parts_motion_reset();
	pe_v14_message_reset();
	pe_v14_activity_reset();
}

bool PE_IsExist(int parts_no)
{
	return !!ht_get_int(parts_table, parts_no, NULL);
}

void PE_SetSpeedupRateByMessageSkip(int parts_no, int rate)
{
	if (rate != 1)
		UNIMPLEMENTED("(%d, %d)");
}

/* 0x5909f0, 0x590a80: the component comes from the get-or-create lookup
 * (0x540250, see PE_GetPartsUpperLeftPosF), so a number above 0 that has
 * none gets one, enabled as every new component is (0x550a9c); only 0 and
 * below have no object, and then nothing is written and false returned. */
void PE_SetEnableSpeedUp(int parts_no, bool enable)
{
	if (parts_no <= 0)
		return;
	parts_get(parts_no)->speed_up_disabled = !enable;
}

bool PE_IsEnableSpeedUp(int parts_no)
{
	if (parts_no <= 0)
		return false;
	return !parts_get(parts_no)->speed_up_disabled;
}

/*
 * Diagnostics (XSYS4_PARTS_CTRL_TRACE=1; off by default, and then nothing
 * here prints): every change of the controller stack (push, pop, move, the
 * active controller, a stack set by a load) as one line with the stack from
 * bottom to top, and summaries of the parts tree (parts_tree_trace) and of
 * the saves and loads of the parts engine (save.c).
 */
bool parts_ctrl_trace_on(void)
{
	static int on = -1;
	if (!ain || ain->version < 14)
		return false;
	if (on < 0) {
		const char *v = getenv("XSYS4_PARTS_CTRL_TRACE");
		on = v && *v && strcmp(v, "0");
	}
	return on;
}

static void ctrl_stack_string(char *buf, size_t n)
{
	size_t len = 0;
	buf[0] = 0;
	for (int i = 0; i < ctrl_stack.nr_controllers && len + 16 < n; i++)
		len += snprintf(buf + len, n - len, "%s%d", i ? " " : "", ctrl_stack.ids[i]);
	if (len + 16 >= n)
		snprintf(buf + len, n - len, " ...");
}

void parts_ctrl_trace(const char *what, int arg)
{
	if (!parts_ctrl_trace_on())
		return;
	char buf[512];
	ctrl_stack_string(buf, sizeof buf);
	NOTICE("PCTL %s arg=%d active=%d nr=%d stack=[%s]", what, arg, ctrl_stack.active,
		ctrl_stack.nr_controllers, buf);
}

// One line per controller: its root, its parts (not counting the root), and
// the top-level parts (those without a parent other than a root) whose
// current state covers the screen; then the parts on no controller of the
// stack (the system overlay controller, an ID that is gone).
void parts_tree_trace(const char *tag)
{
	if (!parts_ctrl_trace_on())
		return;
	char buf[1024];
	struct parts *p;
	for (int i = 0; i <= ctrl_stack.nr_controllers; i++) {
		bool other = i == ctrl_stack.nr_controllers;
		int id = other ? -1 : ctrl_stack.ids[i];
		unsigned nr = 0, top = 0, len = 0, texts = 0, empty = 0, numerals = 0, unknown = 0;
		buf[0] = 0;
		PARTS_LIST_FOREACH(p) {
			if (parts_is_controller_root(p))
				continue;
			if (other ? parts_controller_index(p->controller_no) >= 0 : p->controller_no != id)
				continue;
			nr++;
			// the states that are texts, and those of them without a line
			for (int s = 0; s < PARTS_NR_STATES; s++) {
				if (p->states[s].type == PARTS_TEXT) {
					texts++;
					empty += !p->states[s].text.nr_lines;
				}
				if (p->states[s].type == PARTS_NUMERAL) {
					numerals++;
					unknown += p->states[s].num.unknown_type;
				}
			}
			if (p->parent && !parts_is_controller_root(p->parent))
				continue;
			top++;
			struct parts_common *c = &p->states[p->state].common;
			if ((c->w < 1280 || c->h < 720) && !other)
				continue;
			if (len + 80 < sizeof buf)
				len += snprintf(buf + len, sizeof buf - len, "%s%d:t%d:s%d:a%d:z%d:c%d:%dx%d:ctl%d",
					len ? " " : "", p->no, p->states[p->state].type, p->global.show,
					p->global.alpha, p->global.z, p->clickable, c->w, c->h, p->controller_no);
		}
		if (other && !nr)
			continue;
		NOTICE("PTREE %s ctrl=%d pos=%d root=%d active=%d parts=%u top=%u texts=%u empty-texts=%u numerals=%u numerals-untyped=%u full=[%s]",
			tag, id, other ? -1 : i, other ? 0 : parts_try_get(id) != NULL, ctrl_stack.active, nr, top,
			texts, empty, numerals, unknown, buf);
	}
}

static void ctrl_stack_init(void)
{
	free(ctrl_stack.ids);
	memset(&ctrl_stack, 0, sizeof(ctrl_stack));
	// Add initial default controller
	PE_AddController(-1);
}

// The position in the stack of the controller with this ID, or -1 (also for
// the system overlay controller, which is not in the stack).
int parts_controller_index(int id)
{
	// Controllers pushed and popped in order have ID == position.
	if (id >= 0 && id < ctrl_stack.nr_controllers && ctrl_stack.ids[id] == id)
		return id;
	for (int i = ctrl_stack.nr_controllers - 1; i >= 0; i--) {
		if (ctrl_stack.ids[i] == id)
			return i;
	}
	return -1;
}

// The active controller's position, or the top one's when the active
// controller is not in the stack (none designated, or the system overlay
// controller): 0x53d350.
static int ctrl_active_index(void)
{
	int index = parts_controller_index(ctrl_stack.active);
	return index >= 0 ? index : ctrl_stack.nr_controllers - 1;
}

// The smallest ID that is not in use. The original takes the ID from the
// allocator of free parts numbers, which also hands out the lowest free one
// (0x418650). v14: a parts number from PARTS_CONTROLLER_ID_BASE up, skipping
// a number some parts already has (the script may Wrap a layer ID it kept
// after erasing the layer, which creates a parts of that number); older
// engines: the position, so that pushes and pops keep ID == position.
static int ctrl_alloc_id(void)
{
	int id = ain->version >= 14 ? PARTS_CONTROLLER_ID_BASE : 0;
	while (parts_controller_index(id) >= 0
			|| (ain->version >= 14 && parts_table && parts_exists(id)))
		id++;
	return id;
}

int parts_controller_default_id(int position)
{
	return ain->version >= 14 ? PARTS_CONTROLLER_ID_BASE + position : position;
}

bool parts_is_controller_root(struct parts *parts)
{
	return ain->version >= 14 && parts->no >= PARTS_CONTROLLER_ID_BASE
		&& parts->no == parts->controller_no;
}

// v14: the root parts of a controller, numbered with the controller's ID.
// It has no state, so it is neither drawn nor hit, and saves leave it out.
// Made outside parts_get, so that it hangs under nothing (0x53d24d: the
// table's listener is off while 0x53d220 makes the roots).
static struct parts *ctrl_root_create(int id)
{
	struct parts *root = parts_alloc();
	root->no = id;
	root->controller_no = id;
	root->want_save = false;
	// Neutral for its children: a top-level parts keeps the global z it
	// had without a parent (parts_combine_params adds the parent's).
	root->local.z = root->global.z = 0;
	struct ht_slot *slot = ht_put_int(parts_table, id, NULL);
	slot->value = root;
	parts_list_insert(root);
	return root;
}

struct parts *parts_controller_root(int id)
{
	if (ain->version < 14 || id < PARTS_CONTROLLER_ID_BASE)
		return NULL;
	struct parts *root = parts_try_get(id);
	if (!root && parts_controller_index(id) >= 0)
		root = ctrl_root_create(id);
	return root;
}

// Links a parts that hangs under nothing, or under some controller's root,
// under the root of its own controller (0x53d1d0 -> 0x53afb0, +0x13c and
// +0xbc). A parts with a real parent is left where it is.
static void ctrl_root_attach(struct parts *parts)
{
	struct parts *root = parts_controller_root(parts->controller_no);
	if (root == parts || parts->parent == root)
		return;
	if (parts->parent) {
		if (!parts_is_controller_root(parts->parent))
			return;
		TAILQ_REMOVE(&parts->parent->children, parts, child_list_entry);
		parts->parent = NULL;
	}
	if (root) {
		parts->parent = root;
		TAILQ_INSERT_TAIL(&root->children, parts, child_list_entry);
	}
}

void parts_place_on_controller(struct parts *parts, int id)
{
	parts->controller_no = id;
	parts_list_resort(parts);
	ctrl_root_attach(parts);
}

void parts_controller_relink_roots(void)
{
	if (ain->version < 14)
		return;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!parts_is_controller_root(parts))
			ctrl_root_attach(parts);
	}
}

static void ctrl_insert(int index, int id)
{
	if (ctrl_stack.nr_controllers >= ctrl_stack.cap) {
		int cap = ctrl_stack.cap ? ctrl_stack.cap * 2 : 8;
		ctrl_stack.ids = xrealloc_array(ctrl_stack.ids, ctrl_stack.cap, cap, sizeof(int));
		ctrl_stack.cap = cap;
	}
	memmove(ctrl_stack.ids + index + 1, ctrl_stack.ids + index,
			(ctrl_stack.nr_controllers - index) * sizeof(int));
	ctrl_stack.ids[index] = id;
	ctrl_stack.nr_controllers++;
}

static void ctrl_remove_at(int index)
{
	memmove(ctrl_stack.ids + index, ctrl_stack.ids + index + 1,
			(ctrl_stack.nr_controllers - index - 1) * sizeof(int));
	ctrl_stack.nr_controllers--;
}

// The parts list (the order parts are drawn and hit-tested in) and the
// sprites are sorted by the position of each parts' controller. After the
// controllers at `index` and above changed their positions, sort their parts
// again; parts of one controller keep their order.
static void ctrl_resort_from(int index)
{
	if (!parts_multi_controller || index >= ctrl_stack.nr_controllers)
		return;
	int nr = 0, cap = 0;
	struct parts **moved = NULL;
	struct parts *p;
	PARTS_LIST_FOREACH(p) {
		if (parts_controller_index(p->controller_no) < index)
			continue;
		if (nr >= cap) {
			int new_cap = cap ? cap * 2 : 64;
			moved = xrealloc_array(moved, cap, new_cap, sizeof(struct parts *));
			cap = new_cap;
		}
		moved[nr++] = p;
	}
	for (int i = 0; i < nr; i++)
		parts_list_resort(moved[i]);
	free(moved);
}

// The stack as a save holds it: `nr` controllers with the IDs the save names
// (v14), or without them their default IDs (the position; v14: the root
// number for the position), roots included.
void parts_controller_set_stack(int nr, const int *ids)
{
	nr = max(0, min(nr, PARTS_CONTROLLER_STACK_MAX));
	ctrl_stack.nr_controllers = 0;
	for (int i = 0; i < nr; i++) {
		ctrl_insert(i, ids ? ids[i] : parts_controller_default_id(i));
		parts_controller_root(ctrl_stack.ids[i]);
	}
	parts_ctrl_trace("set-stack", nr);
}

// Adds a new controller to the stack, makes it active and returns its ID.
//
// v14 (0x58a6b0): `index` is the ID of the controller the new one is put
// directly above (0x53d480). With any other value, -1 included, it goes
// directly above the active controller (0x53d3a0, 0x53d350), which need not
// be the top one. Dohna Dohna's scenes pass -1 and its CASPartsLayer passes
// the top controller's ID (AFL_Parts_AddTopLayer).
//
// Older engines: the game only ever passes -1, and the active controller is
// always the top of the stack at that point, so this degenerates to a simple
// push; the new ID is the position.
int PE_AddController(int index)
{
	if (ain->version < 14) {
		if (index != -1)
			VM_ERROR("index != -1 not supported (got %d)", index);
		if (ctrl_stack.nr_controllers > 0 &&
				ctrl_stack.active != ctrl_stack.nr_controllers - 1)
			VM_ERROR("active controller is not at the top of the stack");
		if (ctrl_stack.nr_controllers >= PARTS_CONTROLLER_STACK_MAX)
			VM_ERROR("controller stack overflow");

		int no = ctrl_stack.nr_controllers;
		ctrl_insert(no, no);
		ctrl_stack.active = no;
		parts_ctrl_trace("add", index);
		return no;
	}

	int pos = parts_controller_index(index);
	pos = pos >= 0 ? pos + 1 : ctrl_active_index() + 1;
	// The original adds nothing once there are 10000 controllers and still
	// returns a number (0x53d3bf).
	if (ctrl_stack.nr_controllers >= PARTS_CONTROLLER_STACK_MAX)
		VM_ERROR("controller stack overflow");

	int id = ctrl_alloc_id();
	ctrl_insert(pos, id);
	ctrl_stack.active = id;
	// The ID is the number of the controller's root parts (0x53d220).
	if (parts_table)
		ctrl_root_create(id);
	ctrl_resort_from(pos + 1);
	parts_ctrl_trace("add", index);
	return id;
}

// Releases the parts of the controller `p` belongs to if that is `id`. The
// list returns each erased parts' delegate index (SetEventID), not its
// number: the original collects parts +0x88 (0x53d500 -> 0x5386c0), the field
// SetEventID writes (0x56d580), and EraseLayer hands the list to
// CPartsMessageManager@ReleaseFunctionSetList, which fires each parts'
// DeletedEvent and frees its function set.
static void ctrl_release_parts(struct page **erase_number_list, int id)
{
	struct parts *p = TAILQ_FIRST(&parts_list);
	while (p) {
		struct parts *next = TAILQ_NEXT(p, parts_list_entry);
		if (p->controller_no == id) {
			// The root goes too, but is not in the list: 0x5386c0 walks
			// the root's children.
			if (!parts_is_controller_root(p))
				*erase_number_list = array_pushback(*erase_number_list,
						(union vm_value){.i = p->delegate_index}, AIN_ARRAY_INT, -1);
			if (ain->version >= 14)
				pe_v14_activity_parts_released(p->no);
			parts_release(p->no);
		}
		p = next;
	}
}

// Removes a controller from the stack, releases all parts belonging to it,
// and returns their delegate indices in `erase_number_list`.
//
// v14 (0x53d5f0 -> 0x53d500): `index` is the controller's ID; with any other
// value, -1 included, the active controller is removed. The last controller
// is never removed. The other controllers keep their IDs. When the active
// controller is the one removed, the one below it becomes active.
//
// Older engines: `index` is the position and -1 means the active controller.
// In practice the game only ever passes -1, and the active controller is
// always the top of the stack at that point, so this degenerates to a simple
// pop.
void PE_RemoveController(struct page **erase_number_list, int index)
{
	if (ain->version >= 14) {
		int pos = parts_controller_index(index);
		if (ctrl_stack.nr_controllers <= 1)
			return;
		if (pos < 0)
			pos = ctrl_active_index();
		int id = ctrl_stack.ids[pos];
		ctrl_release_parts(erase_number_list, id);
		ctrl_remove_at(pos);
		if (ctrl_stack.active == id)
			ctrl_stack.active = ctrl_stack.ids[max(pos - 1, 0)];
		ctrl_resort_from(pos);
		parts_ctrl_trace("remove", id);
		return;
	}

	if (index == -1)
		index = ctrl_stack.active;
	if (index < 0 || index >= ctrl_stack.nr_controllers)
		VM_ERROR("invalid controller index %d (nr_controllers=%d)",
		         index, ctrl_stack.nr_controllers);

	// Collect and release parts belonging to this controller; renumber
	// parts owned by controllers above it.
	ctrl_release_parts(erase_number_list, index);
	struct parts *p;
	PARTS_LIST_FOREACH(p) {
		if (p->controller_no > index
				&& p->controller_no < PARTS_CONTROLLER_SYSTEM_OVERLAY)
			p->controller_no--;
	}

	// ID == position: the IDs left are 0..nr_controllers-1 again.
	ctrl_stack.nr_controllers--;
	if (ctrl_stack.nr_controllers == 0) {
		PE_AddController(-1);
	} else if (ctrl_stack.active == index) {
		ctrl_stack.active = ctrl_stack.nr_controllers - 1;
	} else if (ctrl_stack.active > index
			&& ctrl_stack.active != PARTS_CONTROLLER_SYSTEM_OVERLAY) {
		ctrl_stack.active--;
	}
	parts_ctrl_trace("remove", index);
}

// v14 MoveController (0x53d740): moves the controller with this ID to
// position `index` (clamped to 0..length) of the stack as it is before the
// move. The active controller stays the same one.
void parts_controller_move(int id, int index)
{
	index = max(0, min(index, ctrl_stack.nr_controllers));
	int pos = parts_controller_index(id);
	if (pos < 0 || pos == index)
		return;
	if (pos < index)
		index--;
	ctrl_remove_at(pos);
	ctrl_insert(index, id);
	ctrl_resort_from(min(pos, index));
	parts_ctrl_trace("move", id);
}

void PE_set_active_controller(int controller_no)
{
	if (ain->version >= 14) {
		// An ID that is not there leaves no controller designated
		// (0x53d870 returns null and the caller stores it, 0x57ba60).
		if (controller_no != PARTS_CONTROLLER_SYSTEM_OVERLAY
				&& parts_controller_index(controller_no) < 0)
			controller_no = -1;
		bool changed = ctrl_stack.active != controller_no;
		ctrl_stack.active = controller_no;
		if (changed)
			parts_ctrl_trace("set-active", controller_no);
		return;
	}
	if (controller_no == PARTS_CONTROLLER_SYSTEM_OVERLAY ||
			(controller_no >= 0 && controller_no < ctrl_stack.nr_controllers))
		ctrl_stack.active = controller_no;
	else
		VM_ERROR("Invalid controller number: %d", controller_no);
}

int PE_get_active_controller(void)
{
	if (ain->version >= 14 && ctrl_stack.active < 0) {
		// None designated: the top controller acts, and an empty stack
		// gets its default controller first (0x58a6f0 -> 0x53e640).
		if (!ctrl_stack.nr_controllers)
			return PE_AddController(-1);
		return ctrl_stack.ids[ctrl_stack.nr_controllers - 1];
	}
	return ctrl_stack.active;
}

int PE_get_system_controller(void)
{
	return PARTS_CONTROLLER_SYSTEM_OVERLAY;
}

void PE_parts_set_want_save(int parts_no, bool want_save)
{
	parts_get(parts_no)->want_save = want_save;
}

float PE_parts_get_absolute_x(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	return parts ? (float)parts->global.pos.x : 0.0f;
}

float PE_parts_get_absolute_y(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	return parts ? (float)parts->global.pos.y : 0.0f;
}

int PE_parts_get_absolute_z(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	return parts ? parts->global.z : 0;
}

void PE_parts_set_lock_input_state(int parts_no, bool lock)
{
	parts_get(parts_no)->lock_input_state = lock;
}

bool PE_init_parts_movie(int parts_no, int width, int height, int bg_r, int bg_g, int bg_b, int state)
{
	if (!parts_state_valid(--state))
		return false;

	struct parts *parts = parts_get(parts_no);
	struct parts_movie *movie = parts_get_movie(parts, state);

	int sp_no = sact_SP_GetUnuseNum(0);
	struct sact_sprite *sp = sact_create_sprite(sp_no, width, height, bg_r, bg_g, bg_b, 255);
	if (!sp)
		return false;
	// The movie frames are composited by the parts engine via parts_render(),
	// so hide the bound sprite from the scene to avoid double-drawing.
	sprite_set_show(sp, false);

	struct texture *tex = sprite_get_texture(sp);
	movie->sprite_no = sp_no;
	movie->common.texture = *tex; // XXX: textures normally shouldn't be copied like this...
	parts_set_dims(parts, &movie->common, width, height);
	parts_dirty(parts);
	return true;
}

int PE_get_movie_sprite(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return -1;

	struct parts *parts = parts_try_get(parts_no);
	if (!parts || parts->states[state].type != PARTS_MOVIE)
		return -1;

	return parts->states[state].movie.sprite_no;
}

bool PE_CreateParts3DLayerPluginID(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_get(parts_no);
	struct parts_3dlayer *l = parts_get_3dlayer(parts, state);

	if (l->plugin >= 0)
		return false;

	int handle = ReignEngine_create_plugin(RE_SEAL_PLUGIN);
	if (handle < 0)
		return false;

	int sp_no = sact_SP_GetUnuseNum(0);
	struct sact_sprite *sp = sact_create_sprite(sp_no, 1, 1, 0, 0, 0, 255);
	if (!sp) {
		ReignEngine_ReleasePlugin(handle);
		return false;
	}

	if (!ReignEngine_BindPlugin(handle, sp_no)) {
		sact_SP_Delete(sp_no);
		ReignEngine_ReleasePlugin(handle);
		return false;
	}
	// The 3D content is composited by the parts engine via parts_render(), so
	// hide the bound sprite from the scene to avoid double-drawing.
	sprite_set_show(sp, false);

	l->plugin = handle;
	l->sprite_no = sp_no;
	return true;
}

int PE_GetParts3DLayerPluginID(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return -1;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts || parts->states[state].type != PARTS_3DLAYER)
		return -1;
	return parts->states[state].layer3d.plugin;
}

bool PE_ReleaseParts3DLayerPluginID(int parts_no, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts || parts->states[state].type != PARTS_3DLAYER)
		return false;
	struct parts_3dlayer *l = &parts->states[state].layer3d;
	if (l->plugin < 0)
		return false;
	ReignEngine_ReleasePlugin(l->plugin);
	l->plugin = -1;
	if (l->sprite_no >= 0) {
		sact_SP_Delete(l->sprite_no);
		l->sprite_no = -1;
	}
	return true;
}
