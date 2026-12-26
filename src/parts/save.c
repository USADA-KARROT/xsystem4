/* Copyright (C) 2023 Nunuhara Cabbage <nunuhara@haniwa.technology>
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

#include "system4.h"
#include "system4/string.h"

#include "vm/page.h"
#include "parts.h"
#include "system4/ain.h"
#include "vm.h"
#include "parts_internal.h"
#include "../hll/iarray.h"

/*
 * A v14 save ("XPE"; engines before v14 keep their version 3 layout):
 *
 *   version, numeral fonts, [active controller, number of controllers],
 *   the parts records,
 *   the hidden parts' numbers          (version 7 and later),
 *   the 減算色モード parts' numbers     (version 8 and later),
 *   the controller ID section          (version 7 and later, see below).
 *
 * Each list is a count and then the numbers; a parts record has the same
 * layout in versions 6 to 14. The controller ID section is always the
 * last nr + 3 words, whatever precedes it, so a version 7 save with or
 * without it is read as well (and so is a later save without it).
 *
 * Version 8 also has the construction operations 14..22 (the pixel
 * operations, struct parts_cp_pixel) in a parts record's operation list. A
 * reader reads no fields for an operation type it does not know, so a save
 * with a new operation needs a new version; these came with version 8.
 * Version 9 has the text operations 23 and 24 (the fields of 9 and 10).
 * Version 10 has the operations 25 and 26 (the blending fill and the gray
 * scale on the surface's pixels; the fields of 14..22).
 * Version 11 has the operations 27 and 28 (the polygon fills that write the
 * pixel and the alpha, or the alpha; the fields of 14..22).
 * Version 12 has the operation 29 (the scaled copy of a CG of the v14
 * command 14; the fields of 7 and 8).
 * Version 13 has the operations 30 and 31 (the cut copy and the cut, scaled
 * blend of a CG of the v14 commands 12 and 13; the fields of 7 and 8).
 * Version 14 has the operations 32 to 34 (the discs and the sector in a
 * rectangle of the v14 commands 103, 107 and 121; the fields of 14..22).
 *
 * A v14 save can also have the CG deform section (SAVE_CG_DEFORMS) after
 * the lists, before the controller ID section: its mark, a count, and for
 * each parts whose states' CG deforms (parts->cg_deform) are not all its
 * last one (sprite_deform), the number and the three deforms. It is only
 * written when there is such a parts, so other saves are what they were,
 * and a reader that does not know it stops before it (the controller IDs
 * are taken from the end). Without it, every state of a loaded parts has
 * the parts' last deform, which is what was drawn before the states had
 * their own.
 *
 * The optional wheel flag section (SAVE_WHEELABLE) follows CG deforms and
 * precedes controller IDs: its mark, a count and the numbers whose own
 * wheel flag is true. It is absent when all saved flags are false. The
 * effective eligibility is not saved. Controller roots carry their
 * own flag here even though they have no parts record. Older readers stop
 * before this section and still find CG deforms before it and IDs at the
 * end; none of the parts records change.
 *
 * The optional sound name section (SAVE_SOUND_NAMES) follows the wheel
 * flags and precedes the controller IDs: its mark, a count, and for each
 * parts with a sound name (parts->sound_names; the original's component
 * block has its four names, written at 0x551676 and read at 0x551e62) the
 * number and, for each of the four names, its length and then its bytes,
 * one byte a word (so the bytes come back as they were, whatever the string
 * rules). It is written only when a parts has a name. A reader that does not
 * know it stops before it; without it a loaded parts has no names and keeps
 * the sound numbers of its record. The numbers of a parts with names are
 * made from them again.
 *
 * The optional unique ID section (SAVE_UNIQUE_IDS) follows the sound names
 * and precedes the controller IDs: its mark, a count, and for each parts
 * whose record the save has and whose unique ID (SetEventID) is not 0, the
 * number and the ID. Event handlers can validate messages against the saved
 * unique ID. The delegate index remains in the main parts record, so
 * restoring it without its corresponding ID can reject later events.
 * Both values must therefore survive a save/load round trip.
 * This optional section is written only when a saved parts has an ID.
 * A reader that does not recognize the section stops before it.
 * Controller IDs remain available from the final section.
 *
 * The optional v14 numeral section (SAVE_NUMERALS) follows the unique IDs
 * and precedes the controller IDs: its mark, a count, and for each numeral
 * state of the parts whose records the save has, the number, the state,
 * the 表示タイプ, ゼロパディング, 全角, the ＣＧ名 (string or null), the twelve
 * widths of a linked CG, the font (text style and 太さ). A numeral record
 * keeps only the number, its spacing, comma, length and CG font, so without
 * these a font numeral read back was not drawn until the script set its
 * type again (the numbers of the party cards on the map after a retry). It
 * is written only when a saved parts has a numeral state; a reader that
 * does not know it stops before it, and a save without it is read as
 * before (load_parts_numeral).
 */
#define CURRENT_SAVE_VERSION 14
#define SAVE_CG_DEFORMS 0x46444350 /* "PCDF" */
#define SAVE_WHEELABLE 0x45485750 /* "PWHE" */
#define SAVE_SOUND_NAMES 0x444e5350 /* "PSND" */
#define SAVE_UNIQUE_IDS 0x44495550 /* "PUID" */
#define SAVE_NUMERALS 0x4d554e50 /* "PNUM" */
#define SAVE_USER_COMPONENTS 0x43555350 /* "PSUC" */

/*
 * Controllers in a save. The controller fields (the active controller, each
 * parts' controller) hold stack positions, which is what they held while a
 * controller's ID was its position. A v14 save ends with a section that
 * holds the controllers' IDs and the active one (version 7 and later). It
 * is read first, from the end of the buffer, so that the controllers have
 * their IDs and their roots before any parts is loaded (a plain parts can
 * have the number that the default ID of a position would be).
 *
 * A v14 save without the section was written while a controller's ID was
 * its position, or by a build that left the section out for a stack that
 * had only been pushed and popped. Its controllers get the default ID of
 * their positions (the root number for the position) and its parts come
 * back on their controllers. A layer ID that the script kept in the same
 * image is still the old one, though, and names no controller here; a
 * warning says so. Engines before v14 neither write nor read the section.
 *
 * The v14 root parts are not saved: they come with the controllers, and a
 * top-level parts records no parent, as before.
 */
#define SAVE_CONTROLLER_IDS 0x44494350 /* "PCID" */

static int save_controller_no(int id)
{
	int index = parts_controller_index(id);
	return index < 0 ? id : index;
}

static void save_controller_ids(struct iarray_writer *w)
{
	// v14: always, the mark of a save whose IDs are root numbers.
	if (ain->version < 14)
		return;
	iarray_write(w, SAVE_CONTROLLER_IDS);
	iarray_write(w, ctrl_stack.nr_controllers);
	for (int i = 0; i < ctrl_stack.nr_controllers; i++)
		iarray_write(w, ctrl_stack.ids[i]);
	iarray_write(w, ctrl_stack.active);
}

// The section of a save of `nr` controllers: its last nr + 3 words. Returns
// 1 with the IDs (to be freed) and the active controller, 0 without a
// section, and -1 for a section whose IDs are not ones a save writes (below
// the first controller ID, or one given twice).
static int load_controller_ids(struct iarray_reader *r, int version, int nr, int **ids_out,
		int *active_out)
{
	if (ain->version < 14 || version < 7 || nr < 0 || nr > PARTS_CONTROLLER_STACK_MAX)
		return 0;
	unsigned len = nr + 3;
	if (r->size < len || r->size - len < r->pos)
		return 0;
	union vm_value *section = r->data + (r->size - len);
	if (section[0].i != SAVE_CONTROLLER_IDS || section[1].i != nr)
		return 0;
	int *ids = xmalloc(max(nr, 1) * sizeof(int));
	for (int i = 0; i < nr; i++) {
		ids[i] = section[2 + i].i;
		bool valid = ids[i] >= PARTS_CONTROLLER_ID_BASE;
		for (int j = 0; j < i; j++)
			valid &= ids[j] != ids[i];
		if (!valid) {
			free(ids);
			return -1;
		}
	}
	*ids_out = ids;
	*active_out = section[2 + nr].i;
	return 1;
}

// The loaded parts' controller fields are positions; make them IDs, put the
// top-level parts under their roots and make the saved controller active
// (`active` is an ID when the save had the section, else a position).
static void load_controller_finish(int active, bool is_id)
{
	int nr = ctrl_stack.nr_controllers;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (parts_is_controller_root(parts))
			continue;
		if (parts->controller_no >= 0 && parts->controller_no < nr)
			parts->controller_no = ctrl_stack.ids[parts->controller_no];
	}
	if (!is_id && active != PARTS_CONTROLLER_SYSTEM_OVERLAY)
		active = active >= 0 && active < nr ? ctrl_stack.ids[active] : -1;
	PE_set_active_controller(active);
	parts_controller_relink_roots();
}

static void save_parts_params(struct iarray_writer *w, struct parts_params *params)
{
	iarray_write(w, params->z);
	iarray_write_point(w, &params->pos);
	iarray_write(w, params->show);
	iarray_write(w, params->alpha);
	iarray_write_float(w, params->scale.x);
	iarray_write_float(w, params->scale.y);
	iarray_write_float(w, params->rotation.x);
	iarray_write_float(w, params->rotation.y);
	iarray_write_float(w, params->rotation.z);
	iarray_write_color(w, &params->add_color);
	iarray_write_color(w, &params->multiply_color);
}

static void load_parts_params(struct iarray_reader *r, struct parts_params *params)
{
	params->z = iarray_read(r);
	iarray_read_point(r, &params->pos);
	params->show = iarray_read(r);
	params->alpha = iarray_read(r);
	params->scale.x = iarray_read_float(r);
	params->scale.y = iarray_read_float(r);
	params->rotation.x = iarray_read_float(r);
	params->rotation.y = iarray_read_float(r);
	params->rotation.z = iarray_read_float(r);
	iarray_read_color(r, &params->add_color);
	iarray_read_color(r, &params->multiply_color);
}

static void save_parts_cg(struct iarray_writer *w, struct parts_cg *cg)
{
	iarray_write(w, cg->no);
	iarray_write_string_or_null(w, cg->name);
}

static void load_parts_cg(struct iarray_reader *r, struct parts *parts, struct parts_cg *cg)
{
	int no = iarray_read(r);
	struct string *name = iarray_read_string_or_null(r);
	if (name) {
		// parts_cg_set keeps its own copy.
		parts_cg_set(parts, cg, name);
		free_string(name);
	} else if (no) {
		parts_cg_set_by_index(parts, cg, no);
	}
}

static void save_parts_text(struct iarray_writer *w, struct parts_text *text, int version)
{
	iarray_write(w, text->line_space);
	iarray_write_text_style(w, &text->ts);
	// 太さ as PE_SetFont keeps it: it widens the glyph cells of the GBK
	// grid (gfx_text_cn_style_edge), so a layout box needs it back.
	if (version >= 6)
		iarray_write_float(w, text->ts.bold_weight);
	iarray_write(w, text->nr_lines);
	for (unsigned i = 0; i < text->nr_lines; i++) {
		struct string *s = parts_text_line_get(&text->lines[i]);
		iarray_write_string(w, s);
		free_string(s);
	}
}

static bool load_parts_text(struct iarray_reader *r, struct parts *parts,
		struct parts_text *text, int version)
{
	// FIXME: this won't accurately restore the text state if the text style
	//        varies per-character
	text->line_space = iarray_read(r);
	iarray_read_text_style(r, &text->ts);
	if (version >= 6)
		text->ts.bold_weight = iarray_read_float(r);

	text->nr_lines = 0;
	text->lines = NULL;
	text->cursor.x = 0;
	text->cursor.y = 0;

	// save_parts_text keeps each line without its line break: put the
	// breaks back between the lines, so that the text is laid out as
	// PE_SetText laid it out before saving (for every version and
	// character rule: the save is the port's own format).
	// A line is at least its end (the port's own bound; see PE_Load).
	int nr_lines = iarray_read(r);
	if (r->error || nr_lines < 0 || (unsigned)nr_lines > r->size - r->pos)
		return false;
	for (int i = 0; i < nr_lines && !r->error; i++) {
		struct string *line = iarray_read_string(r);
		if (i > 0) {
			struct string *nl = make_string("\n", 1);
			parts_text_append(parts, text, nl);
			free_string(nl);
		}
		parts_text_append(parts, text, line);
		free_string(line);
	}
	return !r->error;
}

static void save_parts_animation(struct iarray_writer *w, struct parts_animation *anim)
{
	iarray_write_string_or_null(w, anim->cg_name);
	iarray_write(w, anim->start_no);
	iarray_write(w, anim->nr_frames);
	iarray_write(w, anim->frame_time);
	iarray_write(w, anim->elapsed);
	iarray_write(w, anim->current_frame);
}

// The frame counts the script's setters take (PE_SetLoopCG).
#define LOAD_ANIMATION_MAX_FRAMES 10000

static bool load_parts_animation(struct iarray_reader *r, struct parts *parts,
		struct parts_animation *anim)
{
	struct string *cg_name = iarray_read_string_or_null(r);
	int start_no = iarray_read(r);
	int nr_frames = iarray_read(r);
	int frame_time = iarray_read(r);
	if (r->error || nr_frames < 0 || nr_frames > LOAD_ANIMATION_MAX_FRAMES) {
		if (cg_name)
			free_string(cg_name);
		return false;
	}

	if (!nr_frames) {
		// An animation with no frames (only its surface area set, or its
		// CG not found) is saved so; it comes back with none.
		if (cg_name)
			free_string(cg_name);
		anim->start_no = start_no;
		anim->frame_time = frame_time;
	} else if (cg_name) {
		parts_animation_set_cg(parts, anim, cg_name, start_no, nr_frames, frame_time);
		free_string(cg_name);
	} else {
		parts_animation_set_cg_by_index(parts, anim, start_no, nr_frames, frame_time);
	}

	anim->elapsed = iarray_read(r);
	anim->current_frame = iarray_read(r);
	return !r->error;
}

static void save_parts_numeral(struct iarray_writer *w, struct parts_numeral *num)
{
	iarray_write(w, num->have_num);
	iarray_write(w, num->num);
	iarray_write(w, num->space);
	iarray_write(w, num->show_comma);
	iarray_write(w, num->length);
	iarray_write(w, num->font_no);
}

static void load_parts_numeral(struct iarray_reader *r, struct parts *parts,
		struct parts_numeral *num)
{
	num->have_num = iarray_read(r);
	num->num = iarray_read(r);
	num->space = iarray_read(r);
	num->show_comma = iarray_read(r);
	num->length = iarray_read(r);
	num->font_no = iarray_read(r);

	// A v14 numeral's 表示タイプ, font, ＣＧ名, 全角 and ゼロパディング are
	// not in the record (XPE 8 and 9); the numeral section after the lists
	// has them (load_numerals). Until then, and in a save without it, one
	// with a CG font is drawn again with it; one without (a font numeral,
	// or a CG numeral with no CG) keeps the size that was read and is not
	// built until the script gives its type.
	if (ain->version >= 14 && num->font_no < 0) {
		num->unknown_type = true;
		return;
	}
	if (num->have_num)
		parts_numeral_set_number(parts, num, num->num);
}

static void save_parts_gauge(struct iarray_writer *w, struct parts_gauge *gauge, int version)
{
	iarray_write(w, gauge->cg_no);
	iarray_write_float(w, gauge->rate);
	if (version >= 5) {
		iarray_write_float(w, gauge->numerator);
		iarray_write_float(w, gauge->denominator);
		iarray_write(w, gauge->reverse);
		iarray_write_string_or_null(w, gauge->cg_name);
	}
}

static void load_parts_gauge(struct iarray_reader *r, struct parts *parts,
		struct parts_gauge *gauge, bool vert, int version)
{
	gauge->cg_no = iarray_read(r);
	gauge->rate = iarray_read_float(r);
	if (version >= 5) {
		gauge->numerator = iarray_read_float(r);
		gauge->denominator = iarray_read_float(r);
		gauge->reverse = !!iarray_read(r);
		gauge->cg_name = iarray_read_string_or_null(r);
	} else {
		// Older XPE records retained only a quotient.
		gauge->numerator = gauge->rate;
		gauge->denominator = 1;
	}
	if (gauge->cg_no >= 0)
		parts_gauge_set_cg_by_index(parts, gauge, gauge->cg_no);
	if (ain->version < 14) {
		if (vert) parts_vgauge_set_rate(parts, gauge, gauge->rate);
		else parts_hgauge_set_rate(parts, gauge, gauge->rate);
	}
}

static void save_parts_cp_op(struct iarray_writer *w, struct parts_cp_op *op)
{
	iarray_write(w, op->type);
	switch (op->type) {
	case PARTS_CP_CREATE:
	case PARTS_CP_CREATE_PIXEL_ONLY:
		iarray_write(w, op->create.w);
		iarray_write(w, op->create.h);
		break;
	case PARTS_CP_CG:
		iarray_write(w, op->cg.no);
		break;
	case PARTS_CP_FILL:
	case PARTS_CP_FILL_ALPHA_COLOR:
	case PARTS_CP_FILL_AMAP:
	case PARTS_CP_FILL_WITH_ALPHA:
	case PARTS_CP_DRAW_RECT:
		iarray_write(w, op->fill.x);
		iarray_write(w, op->fill.y);
		iarray_write(w, op->fill.w);
		iarray_write(w, op->fill.h);
		iarray_write(w, op->fill.r);
		iarray_write(w, op->fill.g);
		iarray_write(w, op->fill.b);
		iarray_write(w, op->fill.a);
		break;
	case PARTS_CP_DRAW_CUT_CG:
	case PARTS_CP_COPY_CUT_CG:
	case PARTS_CP_SCALE_COPY_CG:
	case PARTS_CP_CUT_CG_COPY:
	case PARTS_CP_CUT_CG_SCALE_BLEND:
		iarray_write(w, op->cut_cg.cg_no);
		iarray_write(w, op->cut_cg.dx);
		iarray_write(w, op->cut_cg.dy);
		iarray_write(w, op->cut_cg.dw);
		iarray_write(w, op->cut_cg.dh);
		iarray_write(w, op->cut_cg.sx);
		iarray_write(w, op->cut_cg.sy);
		iarray_write(w, op->cut_cg.sw);
		iarray_write(w, op->cut_cg.sh);
		iarray_write(w, op->cut_cg.interp_type);
		break;
	case PARTS_CP_DRAW_TEXT:
	case PARTS_CP_COPY_TEXT:
	case PARTS_CP_ALPHA_BLEND_TEXT:
	case PARTS_CP_ONLY_ALPHA_TEXT:
		iarray_write_string(w, op->text.text);
		iarray_write(w, op->text.x);
		iarray_write(w, op->text.y);
		iarray_write(w, op->text.line_space);
		iarray_write_text_style(w, &op->text.style);
		break;
	case PARTS_CP_GRAY_FILTER:
		iarray_write(w, op->filter.x);
		iarray_write(w, op->filter.y);
		iarray_write(w, op->filter.w);
		iarray_write(w, op->filter.h);
		iarray_write(w, op->filter.full_size);
		break;
	case PARTS_CP_FILL_PIE_AMAP:
		// Since version 7: older readers read no fields for a type they
		// do not know, and would misread the rest of the save.
		iarray_write(w, op->pie.x);
		iarray_write(w, op->pie.y);
		iarray_write(w, op->pie.rx);
		iarray_write(w, op->pie.ry);
		iarray_write(w, op->pie.start);
		iarray_write(w, op->pie.sweep);
		iarray_write(w, op->pie.a);
		iarray_write(w, op->pie.angle);
		break;
	case PARTS_CP_MUL_AMAP_GRADATION_ROWS:
	case PARTS_CP_MUL_AMAP_GRADATION_COLUMNS:
	case PARTS_CP_BLUR_H:
	case PARTS_CP_BLUR_V:
	case PARTS_CP_FILL_CIRCLE_AMAP:
	case PARTS_CP_FILL_CIRCLE_BLEND:
	case PARTS_CP_FILL_POLYGON_BLEND:
	case PARTS_CP_TILE_CG:
	case PARTS_CP_DRAW_CIRCLE_AMAP:
	case PARTS_CP_BLEND_FILL:
	case PARTS_CP_GRAY_SCALE:
	case PARTS_CP_FILL_POLYGON_PIXEL_AMAP:
	case PARTS_CP_FILL_POLYGON_AMAP:
	case PARTS_CP_FILL_CIRCLE_AMAP_IN_RECT:
	case PARTS_CP_FILL_CIRCLE_BLEND_IN_RECT:
	case PARTS_CP_FILL_PIE_IN_RECT:
		// Since version 8, for the reason given above (the blending fill
		// and the gray scale since version 10, the two polygon fills since
		// version 11, the last three since version 14). One layout for all
		// of them, a polygon's points last.
		iarray_write(w, op->pixel.x);
		iarray_write(w, op->pixel.y);
		iarray_write(w, op->pixel.w);
		iarray_write(w, op->pixel.h);
		iarray_write(w, op->pixel.full);
		iarray_write(w, op->pixel.r);
		iarray_write(w, op->pixel.g);
		iarray_write(w, op->pixel.b);
		iarray_write(w, op->pixel.a);
		iarray_write(w, op->pixel.a2);
		iarray_write(w, op->pixel.radius);
		iarray_write(w, op->pixel.cg_no);
		iarray_write(w, op->pixel.line_width);
		iarray_write(w, op->pixel.nr_points);
		for (int i = 0; i < op->pixel.nr_points * 2; i++)
			iarray_write(w, op->pixel.points[i]);
		break;
	}
}

static struct parts_cp_op *load_parts_cp_op(struct iarray_reader *r)
{
	struct parts_cp_op *op = xcalloc(1, sizeof(struct parts_cp_op));
	op->type = iarray_read(r);
	switch (op->type) {
	case PARTS_CP_CREATE:
	case PARTS_CP_CREATE_PIXEL_ONLY:
		op->create.w = iarray_read(r);
		op->create.h = iarray_read(r);
		break;
	case PARTS_CP_CG:
		op->cg.no = iarray_read(r);
		break;
	case PARTS_CP_FILL:
	case PARTS_CP_FILL_ALPHA_COLOR:
	case PARTS_CP_FILL_AMAP:
	case PARTS_CP_FILL_WITH_ALPHA:
	case PARTS_CP_DRAW_RECT:
		op->fill.x = iarray_read(r);
		op->fill.y = iarray_read(r);
		op->fill.w = iarray_read(r);
		op->fill.h = iarray_read(r);
		op->fill.r = iarray_read(r);
		op->fill.g = iarray_read(r);
		op->fill.b = iarray_read(r);
		op->fill.a = iarray_read(r);
		break;
	case PARTS_CP_DRAW_CUT_CG:
	case PARTS_CP_COPY_CUT_CG:
	case PARTS_CP_SCALE_COPY_CG:
	case PARTS_CP_CUT_CG_COPY:
	case PARTS_CP_CUT_CG_SCALE_BLEND:
		op->cut_cg.cg_no = iarray_read(r);
		op->cut_cg.dx = iarray_read(r);
		op->cut_cg.dy = iarray_read(r);
		op->cut_cg.dw = iarray_read(r);
		op->cut_cg.dh = iarray_read(r);
		op->cut_cg.sx = iarray_read(r);
		op->cut_cg.sy = iarray_read(r);
		op->cut_cg.sw = iarray_read(r);
		op->cut_cg.sh = iarray_read(r);
		op->cut_cg.interp_type = iarray_read(r);
		break;
	case PARTS_CP_DRAW_TEXT:
	case PARTS_CP_COPY_TEXT:
	case PARTS_CP_ALPHA_BLEND_TEXT:
	case PARTS_CP_ONLY_ALPHA_TEXT:
		op->text.text = iarray_read_string(r);
		op->text.x = iarray_read(r);
		op->text.y = iarray_read(r);
		op->text.line_space = iarray_read(r);
		iarray_read_text_style(r, &op->text.style);
		break;
	case PARTS_CP_GRAY_FILTER:
		op->filter.x = iarray_read(r);
		op->filter.y = iarray_read(r);
		op->filter.w = iarray_read(r);
		op->filter.h = iarray_read(r);
		op->filter.full_size = !!iarray_read(r);
		break;
	case PARTS_CP_FILL_PIE_AMAP:
		op->pie.x = iarray_read(r);
		op->pie.y = iarray_read(r);
		op->pie.rx = iarray_read(r);
		op->pie.ry = iarray_read(r);
		op->pie.start = iarray_read(r);
		op->pie.sweep = iarray_read(r);
		op->pie.a = iarray_read(r);
		op->pie.angle = iarray_read(r);
		break;
	case PARTS_CP_MUL_AMAP_GRADATION_ROWS:
	case PARTS_CP_MUL_AMAP_GRADATION_COLUMNS:
	case PARTS_CP_BLUR_H:
	case PARTS_CP_BLUR_V:
	case PARTS_CP_FILL_CIRCLE_AMAP:
	case PARTS_CP_FILL_CIRCLE_BLEND:
	case PARTS_CP_FILL_POLYGON_BLEND:
	case PARTS_CP_TILE_CG:
	case PARTS_CP_DRAW_CIRCLE_AMAP:
	case PARTS_CP_BLEND_FILL:
	case PARTS_CP_GRAY_SCALE:
	case PARTS_CP_FILL_POLYGON_PIXEL_AMAP:
	case PARTS_CP_FILL_POLYGON_AMAP:
	case PARTS_CP_FILL_CIRCLE_AMAP_IN_RECT:
	case PARTS_CP_FILL_CIRCLE_BLEND_IN_RECT:
	case PARTS_CP_FILL_PIE_IN_RECT:
		op->pixel.x = iarray_read(r);
		op->pixel.y = iarray_read(r);
		op->pixel.w = iarray_read(r);
		op->pixel.h = iarray_read(r);
		op->pixel.full = !!iarray_read(r);
		op->pixel.r = iarray_read(r);
		op->pixel.g = iarray_read(r);
		op->pixel.b = iarray_read(r);
		op->pixel.a = iarray_read(r);
		op->pixel.a2 = iarray_read(r);
		op->pixel.radius = iarray_read(r);
		op->pixel.cg_no = iarray_read(r);
		op->pixel.line_width = iarray_read(r);
		op->pixel.nr_points = iarray_read(r);
		// A count this build would not have written reads no points and
		// builds nothing.
		if (op->pixel.nr_points < 0 || op->pixel.nr_points > PARTS_CP_POLYGON_MAX_POINTS)
			op->pixel.nr_points = 0;
		if (op->pixel.nr_points) {
			op->pixel.points = xmalloc(op->pixel.nr_points * 2 * sizeof(int));
			for (int i = 0; i < op->pixel.nr_points * 2; i++)
				op->pixel.points[i] = iarray_read(r);
		}
		// Likewise a circle larger than this build draws: it would be
		// refused at every build (build_fill_circle, build_draw_circle)
		// and is read as one with no radius, which draws nothing. A
		// rectangle's position and size, a centre and a vertex may be any
		// number: the builders clip them in 64 bits, and a limit here
		// would change what a rectangle reaching across the surface from
		// far outside it draws.
		if ((op->type == PARTS_CP_FILL_CIRCLE_AMAP || op->type == PARTS_CP_FILL_CIRCLE_BLEND
					|| op->type == PARTS_CP_DRAW_CIRCLE_AMAP)
				&& (op->pixel.radius > PARTS_CP_CIRCLE_MAX_RADIUS
					|| op->pixel.line_width > PARTS_CP_CIRCLE_MAX_RADIUS)) {
			WARNING("construction operation %d: radius %d, width %d not loaded",
					op->type, op->pixel.radius, op->pixel.line_width);
			op->pixel.radius = 0;
			op->pixel.line_width = 0;
		}
		break;
	}
	return op;
}

static void save_parts_construction_process(struct iarray_writer *w,
		struct parts_construction_process *cproc)
{
	unsigned ops_count_pos = iarray_writer_pos(w);
	iarray_write(w, 0); // size of ops list

	unsigned ops_count = 0;
	struct parts_cp_op *op;
	TAILQ_FOREACH(op, &cproc->ops, entry) {
		save_parts_cp_op(w, op);
		ops_count++;
	}

	iarray_write_at(w, ops_count_pos, ops_count);
}

static bool load_parts_construction_process(struct iarray_reader *r, struct parts *parts,
		struct parts_construction_process *cproc)
{
	int ops_count = iarray_read(r);
	if (r->error || ops_count < 0 || (unsigned)ops_count > r->size - r->pos)
		return false;
	for (int i = 0; i < ops_count && !r->error; i++) {
		struct parts_cp_op *op = load_parts_cp_op(r);
		parts_add_cp_op(cproc, op);
	}
	if (r->error)
		return false;
	parts_build_construction_process(parts, cproc);
	return true;
}

static void save_parts_flash(struct iarray_writer *w, struct parts_flash *flash)
{
	iarray_write_string_or_null(w, flash->name);
	iarray_write(w, flash->stopped);
	iarray_write(w, flash->current_frame);
}

static void load_parts_flash(struct iarray_reader *r, struct parts *parts,
		struct parts_flash *flash)
{
	struct string *name = iarray_read_string_or_null(r);
	parts_flash_load(parts, flash, name);
	free_string(name);
	flash->stopped = !!iarray_read(r);
	parts_flash_seek(flash, iarray_read(r));
}

static void save_parts_flat(struct iarray_writer *w, struct parts_flat *flat)
{
	iarray_write_string_or_null(w, flat->name);
}

static void load_parts_flat(struct iarray_reader *r, struct parts *parts,
		struct parts_flat *flat)
{
	struct string *name = iarray_read_string_or_null(r);
	parts_flat_load(parts, flat, name);
	free_string(name);
	flat->needs_advance = true;
}

static void save_parts_layout_box(struct iarray_writer *w, struct parts_layout_box *lb)
{
	iarray_write(w, lb->layout_type);
	iarray_write(w, lb->wrap);
	iarray_write(w, lb->wrap_size);
	iarray_write(w, lb->align);
	iarray_write(w, lb->padding_top);
	iarray_write(w, lb->padding_bottom);
	iarray_write(w, lb->padding_left);
	iarray_write(w, lb->padding_right);
}

static void load_parts_layout_box(struct iarray_reader *r, struct parts_layout_box *lb)
{
	lb->layout_type = iarray_read(r);
	lb->wrap = iarray_read(r);
	lb->wrap_size = iarray_read(r);
	lb->align = iarray_read(r);
	lb->padding_top = iarray_read(r);
	lb->padding_bottom = iarray_read(r);
	lb->padding_left = iarray_read(r);
	lb->padding_right = iarray_read(r);
}

static void save_parts_state(struct iarray_writer *w, struct parts_state *state, int version)
{
	iarray_write(w, state->type);
	iarray_write(w, state->common.w);
	iarray_write(w, state->common.h);
	iarray_write_point(w, &state->common.origin_offset);
	iarray_write_rectangle(w, &state->common.hitbox);
	iarray_write_rectangle(w, &state->common.surface_area);
	switch (state->type) {
	case PARTS_UNINITIALIZED:
	case PARTS_MOVIE:
	case PARTS_RECT_DETECTION:
	case PARTS_3DLAYER:
		break;
	case PARTS_CG:
		save_parts_cg(w, &state->cg);
		break;
	case PARTS_TEXT:
		save_parts_text(w, &state->text, version);
		break;
	case PARTS_ANIMATION:
		save_parts_animation(w, &state->anim);
		break;
	case PARTS_NUMERAL:
		save_parts_numeral(w, &state->num);
		break;
	case PARTS_HGAUGE:
	case PARTS_VGAUGE:
		save_parts_gauge(w, &state->gauge, version);
		break;
	case PARTS_CONSTRUCTION_PROCESS:
		save_parts_construction_process(w, &state->cproc);
		break;
	case PARTS_FLASH:
		save_parts_flash(w, &state->flash);
		break;
	case PARTS_FLAT:
		save_parts_flat(w, &state->flat);
		break;
	case PARTS_LAYOUT_BOX:
		save_parts_layout_box(w, &state->layout_box);
		break;
	}
}

// False when a count of the state is not one a save has (see PE_Load).
static bool load_parts_state(struct iarray_reader *r, struct parts *parts,
		struct parts_state *state, int version)
{
	parts_state_reset(state, iarray_read(r));
	state->common.w = iarray_read(r);
	state->common.h = iarray_read(r);
	iarray_read_point(r, &state->common.origin_offset);
	iarray_read_rectangle(r, &state->common.hitbox);
	iarray_read_rectangle(r, &state->common.surface_area);
	switch (state->type) {
	case PARTS_UNINITIALIZED:
	case PARTS_MOVIE:
	case PARTS_RECT_DETECTION:
	case PARTS_3DLAYER:
		break;
	case PARTS_CG:
		load_parts_cg(r, parts, &state->cg);
		break;
	case PARTS_TEXT:
		return load_parts_text(r, parts, &state->text, version);
	case PARTS_ANIMATION:
		return load_parts_animation(r, parts, &state->anim);
	case PARTS_NUMERAL:
		load_parts_numeral(r, parts, &state->num);
		break;
	case PARTS_HGAUGE:
		load_parts_gauge(r, parts, &state->gauge, false, version);
		break;
	case PARTS_VGAUGE:
		load_parts_gauge(r, parts, &state->gauge, true, version);
		break;
	case PARTS_CONSTRUCTION_PROCESS:
		return load_parts_construction_process(r, parts, &state->cproc);
	case PARTS_FLASH:
		load_parts_flash(r, parts, &state->flash);
		break;
	case PARTS_FLAT:
		load_parts_flat(r, parts, &state->flat);
		break;
	case PARTS_LAYOUT_BOX:
		load_parts_layout_box(r, &state->layout_box);
		break;
	}
	return true;
}

static void save_parts_motion(struct iarray_writer *w, struct parts_motion *motion)
{
	iarray_write(w, motion->type);
	switch (motion->type) {
	case PARTS_MOTION_POS:
		iarray_write(w, motion->begin.x);
		iarray_write(w, motion->begin.y);
		iarray_write(w, motion->end.x);
		iarray_write(w, motion->end.y);
		break;
	case PARTS_MOTION_ALPHA:
	case PARTS_MOTION_CG:
	case PARTS_MOTION_NUMERAL_NUMBER:
		iarray_write(w, motion->begin.i);
		iarray_write(w, motion->end.i);
		break;
	case PARTS_MOTION_HGAUGE_RATE:
	case PARTS_MOTION_VGAUGE_RATE:
	case PARTS_MOTION_MAG_X:
	case PARTS_MOTION_MAG_Y:
	case PARTS_MOTION_ROTATE_X:
	case PARTS_MOTION_ROTATE_Y:
	case PARTS_MOTION_ROTATE_Z:
		iarray_write_float(w, motion->begin.f);
		iarray_write_float(w, motion->end.f);
		break;
	case PARTS_MOTION_VIBRATION_SIZE:
		iarray_write(w, motion->begin.x);
		iarray_write(w, motion->begin.y);
		break;
	}
	iarray_write(w, motion->begin_time);
	iarray_write(w, motion->end_time);
}

static struct parts_motion *load_parts_motion(struct iarray_reader *r)
{
	struct parts_motion *motion = xcalloc(1, sizeof(struct parts_motion));
	motion->type = iarray_read(r);
	switch (motion->type) {
	case PARTS_MOTION_POS:
		motion->begin.x = iarray_read(r);
		motion->begin.y = iarray_read(r);
		motion->end.x = iarray_read(r);
		motion->end.y = iarray_read(r);
		break;
	case PARTS_MOTION_ALPHA:
	case PARTS_MOTION_CG:
	case PARTS_MOTION_NUMERAL_NUMBER:
		motion->begin.i = iarray_read(r);
		motion->end.i = iarray_read(r);
		break;
	case PARTS_MOTION_HGAUGE_RATE:
	case PARTS_MOTION_VGAUGE_RATE:
	case PARTS_MOTION_MAG_X:
	case PARTS_MOTION_MAG_Y:
	case PARTS_MOTION_ROTATE_X:
	case PARTS_MOTION_ROTATE_Y:
	case PARTS_MOTION_ROTATE_Z:
		motion->begin.f = iarray_read_float(r);
		motion->end.f = iarray_read_float(r);
		break;
	case PARTS_MOTION_VIBRATION_SIZE:
		motion->begin.x = iarray_read(r);
		motion->begin.y = iarray_read(r);
		break;
	}
	motion->begin_time = iarray_read(r);
	motion->end_time = iarray_read(r);
	return motion;
}

static void save_parts(struct iarray_writer *w, struct parts *parts, int version)
{
	iarray_write(w, parts->no);
	iarray_write(w, parts->state);
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		save_parts_state(w, &parts->states[i], version);
	}

	save_parts_params(w, &parts->local);
	save_parts_params(w, &parts->global);
	// A top-level parts hangs under its controller's root (v14), which is
	// not saved: it records no parent, as it did without the roots.
	iarray_write(w, parts->parent && !parts_is_controller_root(parts->parent)
			? parts->parent->no : -1);
	iarray_write(w, parts->delegate_index);
	iarray_write(w, parts->sprite_deform);
	iarray_write(w, parts->clickable);
	iarray_write(w, parts->on_cursor_sound);
	iarray_write(w, parts->on_click_sound);
	iarray_write(w, parts->origin_mode);
	// XXX: no need to save pending parent since we called UpdateComponent first
	iarray_write(w, parts->linked_to);
	iarray_write(w, parts->linked_from);
	iarray_write(w, parts->draw_filter);
	iarray_write(w, parts->message_window);
	iarray_write(w, parts->alpha_clipper_parts_no);
	if (version >= 4) {
		iarray_write(w, parts->clip_enabled);
		iarray_write_rectangle(w, &parts->clip_area);
	}
	if (version >= 5) {
		iarray_write(w, parts->component_type);
		for (int i = 0; i < PARTS_NR_STATES; i++)
			iarray_write(w, parts->component_state_type[i]);
	}
	if (version >= 6) {
		// Loading does not run the pactex loader again.
		iarray_write(w, parts->pactex_canvas_w);
		iarray_write(w, parts->pactex_canvas_h);
	}
	// TODO: once the Rance 9 save format stabilizes, bump save version
	// and save unconditionally
	if (parts_multi_controller) {
		iarray_write(w, save_controller_no(parts->controller_no));
		iarray_write(w, parts->pass_cursor);
		iarray_write(w, parts->lock_input_state);
		iarray_write(w, parts->margin_top);
		iarray_write(w, parts->margin_bottom);
		iarray_write(w, parts->margin_left);
		iarray_write(w, parts->margin_right);
		iarray_write(w, parts->draggable);
	}

	unsigned motion_count_pos = iarray_writer_pos(w);
	iarray_write(w, 0); // size of motion list

	unsigned motion_count = 0;
	struct parts_motion *motion;
	TAILQ_FOREACH(motion, &parts->motion, entry) {
		save_parts_motion(w, motion);
		motion_count++;
	}

	iarray_write_at(w, motion_count_pos, motion_count);
}

// What follows a parts record's number and state, into `parts`. Returns NULL,
// or why it cannot be loaded.
static const char *load_parts_record(struct iarray_reader *r, struct parts *parts, int state,
		int version)
{
	parts->state = state;
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		if (!load_parts_state(r, parts, &parts->states[i], version))
			return "a parts record's state has a count it cannot have";
	}

	load_parts_params(r, &parts->local);
	load_parts_params(r, &parts->global);
	parts->pending_parent = iarray_read(r);
	parts->delegate_index = iarray_read(r);
	parts->sprite_deform = iarray_read(r);
	// v14: the states' own deforms come with the CG deform section, if
	// the save has one for this parts (load_cg_deforms).
	for (int i = 0; i < PARTS_NR_STATES; i++)
		parts->cg_deform[i] = parts->sprite_deform;
	parts->clickable = iarray_read(r);
	parts->on_cursor_sound = iarray_read(r);
	parts->on_click_sound = iarray_read(r);
	parts->origin_mode = iarray_read(r);
	parts->linked_to = iarray_read(r);
	parts->linked_from = iarray_read(r);
	parts->draw_filter = iarray_read(r);
	if (version > 0)
		parts->message_window = iarray_read(r);
	if (version > 2)
		parts->alpha_clipper_parts_no = iarray_read(r);
	if (version >= 4) {
		parts->clip_enabled = !!iarray_read(r);
		iarray_read_rectangle(r, &parts->clip_area);
	}
	if (version >= 5) {
		parts->component_type = iarray_read(r);
		for (int i = 0; i < PARTS_NR_STATES; i++)
			parts->component_state_type[i] = iarray_read(r);
	} else if (ain->version >= 14) {
		// Old records have no widget metadata. Recover gauge types before
		// AIN CompParts queries them (a getter must not be needed first).
		for (int i = 0; i < PARTS_NR_STATES; i++) {
			if (parts->states[i].type == PARTS_HGAUGE || parts->states[i].type == PARTS_VGAUGE) {
				parts->component_type = 18;
				parts->component_state_type[i] = parts->states[i].type == PARTS_HGAUGE ? 22 : 23;
			}
		}
	}
	if (version >= 6) {
		parts->pactex_canvas_w = iarray_read(r);
		parts->pactex_canvas_h = iarray_read(r);
	}
	// The transform is not saved (v14); a child's is combined once its
	// parent is attached, by the update PE_Load ends with.
	parts_load_transform(parts);
	// A v14 panel written before its colour kept the alpha.
	if (ain->version >= 14 && parts->component_type == 14)
		parts_panel_load_blended(parts);
	// TODO: once the Rance 9 save format stabilizes, bump save version
	// and load based on version check
	if (parts_multi_controller) {
		parts->controller_no = iarray_read(r);
		parts->pass_cursor = iarray_read(r);
		parts->lock_input_state = iarray_read(r);
		parts->margin_top = iarray_read(r);
		parts->margin_bottom = iarray_read(r);
		parts->margin_left = iarray_read(r);
		parts->margin_right = iarray_read(r);
		parts->draggable = iarray_read(r);
	}

	int motion_count = iarray_read(r);
	if (r->error)
		return "the data ends in a parts record";
	if (motion_count < 0 || (unsigned)motion_count > r->size - r->pos)
		return "a parts record's motion count is not one it can have";
	for (int i = 0; i < motion_count && !r->error; i++) {
		struct parts_motion *motion = load_parts_motion(r);
		parts_add_motion(parts, motion);
	}
	if (r->error)
		return "the data ends in a parts record";

	parts_list_resort(parts);
	parts_component_dirty(parts);
	parts_recalculate_hitbox(parts);
	return NULL;
}

// One parts record. Returns NULL, or why the record cannot be loaded (see
// PE_Load). A number of 0 or below is loaded as any other: saves have such
// records (parts with no state).
static const char *load_parts(struct iarray_reader *r, int version)
{
	int no = iarray_read(r);
	int state = iarray_read(r);
	if (r->error)
		return "the data ends in a parts record";
	if (state < 0 || state >= PARTS_NR_STATES)
		return "a parts record's state is not one of its three";
	struct parts *existing = parts_try_get(no);
	if (existing && parts_is_controller_root(existing))
		return "a parts record has the number of a layer";
	struct parts *parts = parts_get(no);
	return load_parts_record(r, parts, state, version);
}

// The parent numbers of the records make no loop: the update that links a
// child to its parent would not end (parts_has_dirty_parent; the port's own
// check, the script's setter refuses a loop too). A number that names no
// parts is left as it was (a save without hidden parts can leave a parent
// out).
struct load_parent { int no, parent, mark; };

static int load_parent_cmp(const void *a, const void *b)
{
	int x = ((const struct load_parent *)a)->no, y = ((const struct load_parent *)b)->no;
	return (x > y) - (x < y);
}

static int load_parent_find(struct load_parent *l, int n, int no)
{
	if (no < 0)
		return -1;
	struct load_parent key = { .no = no };
	struct load_parent *p = bsearch(&key, l, n, sizeof *l, load_parent_cmp);
	return p ? (int)(p - l) : -1;
}

static bool load_parents_acyclic(void)
{
	int n = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts)
		n++;
	struct load_parent *l = xcalloc(max(n, 1), sizeof *l);
	int i = 0;
	PARTS_LIST_FOREACH(parts) {
		l[i].no = parts->no;
		l[i].parent = parts->pending_parent;
		i++;
	}
	qsort(l, n, sizeof *l, load_parent_cmp);
	// mark: 0 not seen, 1 on the chain from s, 2 known to end
	bool ok = true;
	for (int s = 0; s < n && ok; s++) {
		int j = s;
		while (j >= 0 && !l[j].mark) {
			l[j].mark = 1;
			j = load_parent_find(l, n, l[j].parent);
		}
		ok = j < 0 || l[j].mark == 2;
		for (int k = s; k >= 0 && l[k].mark == 1; k = load_parent_find(l, n, l[k].parent))
			l[k].mark = 2;
	}
	free(l);
	return ok;
}

static void save_numeral_fonts(struct iarray_writer *w)
{
	iarray_write(w, parts_nr_numeral_fonts);
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		iarray_write(w, font->type);
		iarray_write(w, font->cg_no);
		for (int i = 0; i < 12; i++) {
			iarray_write(w, font->width[i]);
		}
	}
}

static void load_numeral_fonts(struct iarray_reader *r)
{
	parts_nr_numeral_fonts = iarray_read(r);
	parts_numeral_fonts = xcalloc(parts_nr_numeral_fonts, sizeof(struct parts_numeral_font));
	for (int i = 0; i < parts_nr_numeral_fonts; i++) {
		struct parts_numeral_font *font = &parts_numeral_fonts[i];
		font->type = iarray_read(r);
		font->cg_no = iarray_read(r);
		for (int i = 0; i < 12; i++) {
			font->width[i] = iarray_read(r);
		}
		parts_numeral_font_init(font);
	}
}

static bool cg_deforms_differ(struct parts *parts)
{
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		if (parts->cg_deform[i] != parts->sprite_deform)
			return true;
	}
	return false;
}

// The CG deform section (see CURRENT_SAVE_VERSION), for the parts the
// parts list has.
static void save_cg_deforms(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts) || !cg_deforms_differ(parts))
			continue;
		if (!count) {
			iarray_write(w, SAVE_CG_DEFORMS);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, parts->no);
		for (int i = 0; i < PARTS_NR_STATES; i++)
			iarray_write(w, parts->cg_deform[i]);
		count++;
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

// A section that does not read as one fails the load (and so do the
// sections below).
static bool load_cg_deforms(struct iarray_reader *r)
{
	if (r->error)
		return false;
	if (r->pos >= r->size || r->data[r->pos].i != SAVE_CG_DEFORMS)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > (r->size - r->pos) / (1 + PARTS_NR_STATES))
		return false;
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		int deform[PARTS_NR_STATES];
		for (int s = 0; s < PARTS_NR_STATES; s++)
			deform[s] = iarray_read(r);
		if (r->error)
			return false;
		struct parts *parts = parts_try_get(no);
		if (parts)
			memcpy(parts->cg_deform, deform, sizeof deform);
	}
	return true;
}

/* Native 0x551648 and 0x551e4e persist the component's own flag. XPE uses
 * an optional section instead of changing its existing parts records. */
static void save_wheelable(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!parts->wheelable)
			continue;
		if (parts_is_controller_root(parts)) {
			// Controller roots survive independently of parts records,
			// whose want_save and visibility filters do not describe them.
			if (parts_controller_index(parts->no) < 0)
				continue;
		} else if (!parts->want_save || (!save_hidden && !parts->global.show)) {
			continue;
		}
		if (!count) {
			iarray_write(w, SAVE_WHEELABLE);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, parts->no);
		count++;
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

static bool load_wheelable(struct iarray_reader *r)
{
	if (r->error || r->pos >= r->size || r->data[r->pos].i != SAVE_WHEELABLE)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > r->size - r->pos)
		return false;
	// Multi-controller loads already rebuilt these from PCID. A single
	// controller with no saved child has no load_parts call to recreate its
	// root, so rebuild only the roots named by the existing controller stack.
	// Entries in this optional section must never create arbitrary parts.
	for (int i = 0; i < ctrl_stack.nr_controllers; i++)
		parts_controller_root(ctrl_stack.ids[i]);
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		struct parts *parts = no > 0 ? parts_try_get(no) : NULL;
		if (parts)
			parts->wheelable = true;
	}
	return true;
}

static bool parts_has_sound_name(struct parts *parts)
{
	for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++) {
		if (parts->sound_names[i] && parts->sound_names[i]->size)
			return true;
	}
	return false;
}

// The sound name section (see CURRENT_SAVE_VERSION), for the parts whose
// records the save has.
static void save_sound_names(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts) || !parts_has_sound_name(parts))
			continue;
		if (!count) {
			iarray_write(w, SAVE_SOUND_NAMES);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, parts->no);
		for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++) {
			struct string *name = parts->sound_names[i];
			int len = name ? name->size : 0;
			iarray_write(w, len);
			for (int k = 0; k < len; k++)
				iarray_write(w, (uint8_t)name->text[k]);
		}
		count++;
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

// A section that does not read as one fails the load.
static bool load_sound_names(struct iarray_reader *r)
{
	if (r->error)
		return false;
	if (r->pos >= r->size || r->data[r->pos].i != SAVE_SOUND_NAMES)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > r->size - r->pos)
		return false;
	char *buf = NULL;
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		struct parts *parts = no > 0 ? parts_try_get(no) : NULL;
		for (int s = 0; s < PARTS_NR_SOUND_NAMES; s++) {
			int len = iarray_read(r);
			if (r->error || len < 0 || (unsigned)len > r->size - r->pos) {
				free(buf);
				return false;
			}
			buf = xrealloc(buf, len + 1);
			for (int k = 0; k < len; k++)
				buf[k] = iarray_read(r);
			buf[len] = 0;
			if (parts && len)
				parts_set_sound_name(parts, s, buf, len);
		}
	}
	free(buf);
	return true;
}

// The unique ID section (see CURRENT_SAVE_VERSION), for the parts whose
// records the save has.
static void save_unique_ids(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts) || !parts->unique_id)
			continue;
		if (!count) {
			iarray_write(w, SAVE_UNIQUE_IDS);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, parts->no);
		iarray_write(w, parts->unique_id);
		count++;
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

// A section that does not read as one fails the load.
static bool load_unique_ids(struct iarray_reader *r)
{
	if (r->error)
		return false;
	if (r->pos >= r->size || r->data[r->pos].i != SAVE_UNIQUE_IDS)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > (r->size - r->pos) / 2)
		return false;
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		int id = iarray_read(r);
		struct parts *parts = no > 0 ? parts_try_get(no) : NULL;
		if (parts)
			parts->unique_id = id;
	}
	return true;
}

// What a numeral record leaves out (see CURRENT_SAVE_VERSION).
static void save_numeral_values(struct iarray_writer *w, struct parts_numeral *num)
{
	iarray_write(w, num->show_type);
	iarray_write(w, num->zero_pad);
	iarray_write(w, num->full_pitch);
	iarray_write_string_or_null(w, num->cg_name);
	for (int i = 0; i < 12; i++)
		iarray_write(w, num->cg_widths[i]);
	iarray_write_text_style(w, &num->font);
	iarray_write_float(w, num->font.bold_weight);
}

// Reads them; with a parts whose state s is a numeral, they become its own
// and it is drawn again as its setters draw it. False when the data ends.
static bool load_numeral_values(struct iarray_reader *r, struct parts *parts, int s)
{
	int show_type = iarray_read(r);
	bool zero_pad = iarray_read(r);
	bool full_pitch = iarray_read(r);
	struct string *cg_name = iarray_read_string_or_null(r);
	int widths[12];
	for (int k = 0; k < 12; k++)
		widths[k] = iarray_read(r);
	struct text_style ts = {0};
	iarray_read_text_style(r, &ts);
	ts.bold_weight = iarray_read_float(r);
	if (r->error || !parts || s < 0 || s >= PARTS_NR_STATES
	    || parts->states[s].type != PARTS_NUMERAL
	    || show_type < 0 || show_type > PARTS_NUMERAL_SHOW_FONT) {
		if (cg_name)
			free_string(cg_name);
		return !r->error;
	}
	struct parts_numeral *num = &parts->states[s].num;
	num->show_type = show_type;
	num->zero_pad = zero_pad;
	num->full_pitch = full_pitch;
	if (num->cg_name)
		free_string(num->cg_name);
	num->cg_name = cg_name;
	memcpy(num->cg_widths, widths, sizeof widths);
	num->font = ts;
	num->unknown_type = false;
	parts_numeral_update(parts, num);
	return true;
}

// The v14 numeral section (see CURRENT_SAVE_VERSION), for the parts whose
// records the save has.
static void save_numerals(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts))
			continue;
		for (int s = 0; s < PARTS_NR_STATES; s++) {
			if (parts->states[s].type != PARTS_NUMERAL)
				continue;
			struct parts_numeral *num = &parts->states[s].num;
			if (!count) {
				iarray_write(w, SAVE_NUMERALS);
				count_pos = iarray_writer_pos(w);
				iarray_write(w, 0);
			}
			iarray_write(w, parts->no);
			iarray_write(w, s);
			save_numeral_values(w, num);
			count++;
		}
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

// A section that does not read as one fails the load. A numeral of the
// section is drawn again as its setters draw it (its CG font, the index the
// record has, is in the save's numeral fonts).
static bool load_numerals(struct iarray_reader *r)
{
	if (r->error)
		return false;
	if (r->pos >= r->size || r->data[r->pos].i != SAVE_NUMERALS)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > r->size - r->pos)
		return false;
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		int s = iarray_read(r);
		if (r->error || !load_numeral_values(r, no > 0 ? parts_try_get(no) : NULL, s))
			return false;
	}
	return true;
}

/* The component's strings are bytes, not character codes. */
static void save_uc_string(struct iarray_writer *w, const char *str)
{
	int len = str ? strlen(str) : -1;
	iarray_write(w, len);
	for (int i = 0; i < len; i++)
		iarray_write(w, (unsigned char)str[i]);
}

static char *load_uc_string(struct iarray_reader *r, bool *ok)
{
	int len = iarray_read(r);
	if (r->error || len < -1 || (len >= 0 && (unsigned)len > r->size - r->pos)) {
		*ok = false;
		return NULL;
	}
	if (len == -1)
		return NULL;
	char *s = xmalloc((size_t)len + 1);
	for (int i = 0; i < len; i++) {
		int c = iarray_read(r);
		if (c <= 0 || c > 255) *ok = false;
		s[i] = c;
	}
	s[len] = 0;
	return s;
}

static void save_user_components(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, length_pos = 0, start = 0;
	int count = 0;
	struct parts *p;
	PARTS_LIST_FOREACH(p) {
		if (!p->want_save || parts_is_controller_root(p) || (!save_hidden && !p->global.show))
			continue;
		if (!p->user_component_name && !p->nr_uc_data)
			continue;
		if (!count) {
			iarray_write(w, SAVE_USER_COMPONENTS);
			length_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
			start = iarray_writer_pos(w);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, p->no);
		save_uc_string(w, p->user_component_name);
		iarray_write(w, p->nr_uc_data / 2);
		for (int i = 0; i + 1 < p->nr_uc_data; i += 2) {
			save_uc_string(w, p->uc_data[i]);
			save_uc_string(w, p->uc_data[i + 1]);
		}
		count++;
	}
	if (count) {
		iarray_write_at(w, count_pos, count);
		iarray_write_at(w, length_pos, iarray_writer_pos(w) - start);
	}
}

static bool read_user_components(struct iarray_reader *r, bool apply)
{
	if (r->error) return false;
	if (r->pos >= r->size || r->data[r->pos].i != SAVE_USER_COMPONENTS)
		return true;
	iarray_read(r);
	int length = iarray_read(r);
	if (r->error || length < 0 || (unsigned)length > r->size - r->pos)
		return false;
	struct iarray_reader section = *r;
	section.size = section.pos + length;
	struct iarray_reader *outer = r;
	r = &section;
	int count = iarray_read(r);
	if (r->error || count < 0 || (unsigned)count > (r->size - r->pos) / 3)
		return false;
	for (int i = 0; i < count; i++) {
		int no = iarray_read(r);
		bool ok = true;
		char *name = load_uc_string(r, &ok);
		int pairs = iarray_read(r);
		if (!ok || r->error || pairs < 0 || (unsigned)pairs > (r->size - r->pos) / 2) {
			free(name);
			return false;
		}
		struct parts *p = apply && no > 0 ? parts_try_get(no) : NULL;
		if (p) {
			free(p->user_component_name);
			p->user_component_name = name;
		} else {
			free(name);
		}
		for (int j = 0; j < pairs; j++) {
			char *key = load_uc_string(r, &ok);
			char *value = load_uc_string(r, &ok);
			if (!ok || !key || !value || r->error) {
				free(key);
				free(value);
				return false;
			}
			if (p) parts_uc_data_set(p, key, value);
			free(key);
			free(value);
		}
	}
	if (r->error || r->pos != r->size)
		return false;
	outer->pos = r->pos;
	return true;
}

static bool load_user_components(struct iarray_reader *r)
{
	struct iarray_reader check = *r;
	if (!read_user_components(&check, false))
		return false;
	return read_user_components(r, true);
}

/* Native 0x551771 -> 0x55179a writes the component's speed-up flag (parts
 * +0x22d, its parameter block's +0x1a9) with the block, and 0x551ee9 reads
 * it back for data version 36 and later. XPE keeps the numbers of the saved
 * parts that have it disabled in an optional section after the activity
 * section (the controller ID section stays the end). A reader that does not
 * know it stops before it; without it every parts is enabled, as a new
 * parts is (0x550a9c). Controller roots have no record and are not listed. */
#define SAVE_SPEED_UP_DISABLED 0x55505350 /* "PSPU" */

static void save_speed_up_disabled(struct iarray_writer *w, bool save_hidden)
{
	unsigned count_pos = 0, count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts) || !parts->speed_up_disabled)
			continue;
		if (!count) {
			iarray_write(w, SAVE_SPEED_UP_DISABLED);
			count_pos = iarray_writer_pos(w);
			iarray_write(w, 0);
		}
		iarray_write(w, parts->no);
		count++;
	}
	if (count)
		iarray_write_at(w, count_pos, count);
}

// A section that does not read as one fails the load. A number sets only a
// parts the records made; it never makes one. Without apply, it is only
// read.
static bool load_speed_up_disabled(struct iarray_reader *r, bool apply)
{
	if (r->error || r->pos >= r->size || r->data[r->pos].i != SAVE_SPEED_UP_DISABLED)
		return true;
	iarray_read(r);
	int nr = iarray_read(r);
	if (r->error || nr < 0 || (unsigned)nr > r->size - r->pos)
		return false;
	for (int i = 0; i < nr; i++) {
		int no = iarray_read(r);
		struct parts *parts = apply && no > 0 ? parts_try_get(no) : NULL;
		if (parts && !parts_is_controller_root(parts))
			parts->speed_up_disabled = true;
	}
	return true;
}

/*
 * SaveParts / LoadParts (v14): one parts as an array of integers, and a parts
 * made from it. A script copies a parts with them: it takes the parts out of
 * its parent and its children out of the parts, saves it, loads the array as
 * a free number and puts the parts and its children back. The array is only
 * for that; its layout is the port's own and no save has it:
 *
 *   "PCPY", PARTS_COPY_VERSION, the number of words, a checksum of the words
 *   after it, the controller, the parts record (save_parts, in the layout of
 *   CURRENT_SAVE_VERSION), the values the record leaves out
 *   (save_copy_values).
 *
 * The original (cases 865 and 866: 0x540a40 -> 0x5389a0, 0x540b40 ->
 * 0x538a50) writes the component's parameter block and its widget, and reads
 * them into the parts with the number given. From there:
 *   - the delegate index and the unique ID (+0x88, +0x8c) stay those of the
 *     parts loaded into (0x56d9a0 puts them back), so a copy has none;
 *   - the numbers of other parts in the block, the alpha clipper (+0x120) and
 *     the parts whose cursor shows this one (+0x124), are read as they were
 *     written: the copy is clipped by and shown with the same parts.
 * The block also has the parent's number and the children's. A copy here has
 * neither, whatever the parts had: it hangs under the root of the controller
 * the parts was on, like a parts without a parent (the script's parts has no
 * parent and no children when it is saved).
 *
 * Not copied, with a warning: what a check box, a radio box, a scroll bar or
 * a message window keeps beside the states, and a movie or 3D layer. Not
 * copied, as they are the input's: the hover and key state; a parts under
 * the cursor gives a copy in its normal state.
 */
#define PARTS_COPY_VERSION 1
#define PARTS_COPY_HEADER "PCPY"
#define PARTS_COPY_HEADER_WORDS (sizeof(PARTS_COPY_HEADER) + 3)

static int parts_copy_checksum(int sum, int word)
{
	return (int)(((uint32_t)sum ^ (uint32_t)word) * 16777619u);
}

static bool parts_copy_leaves_out(struct parts *parts)
{
	static const struct parts_scrollbar no_scrollbar;
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		if (parts->states[i].type == PARTS_MOVIE || parts->states[i].type == PARTS_3DLAYER)
			return true;
	}
	return parts->checkbox || parts->radio_box || parts->scrollbar_look || parts->message
		|| memcmp(&parts->scrollbar, &no_scrollbar, sizeof no_scrollbar);
}

static void save_copy_values(struct iarray_writer *w, struct parts *parts)
{
	iarray_write(w, parts->is_hovered);
	iarray_write(w, parts->want_save);
	iarray_write(w, parts->pixel_hittest);
	iarray_write(w, parts->edit_hidden);
	iarray_write(w, parts->sub_color_mode);
	iarray_write(w, parts->wheelable);
	iarray_write(w, parts->speed_up_disabled);
	iarray_write(w, parts->message_window_effect_link);
	iarray_write(w, parts->local.reverse_lr);
	iarray_write(w, parts->local.reverse_tb);
	for (int i = 0; i < PARTS_NR_STATES; i++)
		iarray_write(w, parts->cg_deform[i]);
	for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++)
		save_uc_string(w, parts->sound_names[i] ? parts->sound_names[i]->text : NULL);
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		if (parts->states[i].type != PARTS_NUMERAL)
			continue;
		iarray_write(w, parts->states[i].num.unknown_type);
		if (!parts->states[i].num.unknown_type)
			save_numeral_values(w, &parts->states[i].num);
	}
	save_uc_string(w, parts->user_component_name);
	iarray_write(w, parts->nr_uc_data / 2);
	for (int i = 0; i + 1 < parts->nr_uc_data; i += 2) {
		save_uc_string(w, parts->uc_data[i]);
		save_uc_string(w, parts->uc_data[i + 1]);
	}
	save_uc_string(w, parts->button_cg_name);
	iarray_write(w, parts->button_disabled);
	const struct parts_button_text *bt = parts->button_text;
	iarray_write(w, bt != NULL);
	if (bt) {
		save_uc_string(w, bt->text);
		iarray_write(w, bt->font.type);
		iarray_write(w, bt->font.size);
		iarray_write(w, bt->font.r);
		iarray_write(w, bt->font.g);
		iarray_write(w, bt->font.b);
		iarray_write_float(w, bt->font.bold);
		iarray_write_float(w, bt->font.edge);
		iarray_write(w, bt->font.edge_r);
		iarray_write(w, bt->font.edge_g);
		iarray_write(w, bt->font.edge_b);
		iarray_write(w, bt->text_pos);
		iarray_write(w, bt->char_space);
		iarray_write(w, bt->line_space);
	}
}

// Into a new parts whose record was loaded. False when the data ends or has
// a string that is not one.
static bool load_copy_values(struct iarray_reader *r, struct parts *parts)
{
	bool ok = true;
	if (iarray_read(r))
		parts->state = PARTS_STATE_DEFAULT;
	parts->want_save = !!iarray_read(r);
	parts->pixel_hittest = !!iarray_read(r);
	parts_set_edit_hidden(parts, !!iarray_read(r));
	parts_set_sub_color_mode(parts, !!iarray_read(r));
	parts->wheelable = !!iarray_read(r);
	parts->speed_up_disabled = !!iarray_read(r);
	parts_set_message_window_effect_link(parts, !!iarray_read(r));
	bool reverse_lr = !!iarray_read(r);
	bool reverse_tb = !!iarray_read(r);
	parts_set_reverse(parts, reverse_lr, reverse_tb);
	for (int i = 0; i < PARTS_NR_STATES; i++)
		parts->cg_deform[i] = iarray_read(r);
	for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++) {
		char *name = load_uc_string(r, &ok);
		if (name && name[0])
			parts_set_sound_name(parts, i, name, strlen(name));
		free(name);
	}
	for (int i = 0; i < PARTS_NR_STATES; i++) {
		if (parts->states[i].type != PARTS_NUMERAL)
			continue;
		if (!iarray_read(r) && !load_numeral_values(r, parts, i))
			return false;
	}
	free(parts->user_component_name);
	parts->user_component_name = load_uc_string(r, &ok);
	int pairs = iarray_read(r);
	if (!ok || r->error || pairs < 0 || (unsigned)pairs > (r->size - r->pos) / 2)
		return false;
	for (int i = 0; i < pairs; i++) {
		char *key = load_uc_string(r, &ok);
		char *value = load_uc_string(r, &ok);
		ok = ok && key && value;
		if (ok)
			parts_uc_data_set(parts, key, value);
		free(key);
		free(value);
		if (!ok)
			return false;
	}
	// The states are in the record as they were built: nothing is built here.
	free(parts->button_cg_name);
	parts->button_cg_name = load_uc_string(r, &ok);
	parts->button_disabled = !!iarray_read(r);
	if (iarray_read(r)) {
		char *text = load_uc_string(r, &ok);
		parts_button_text_set(parts, text);
		free(text);
		struct parts_button_text *bt = parts_get_button_text(parts);
		bt->font.type = iarray_read(r);
		bt->font.size = iarray_read(r);
		bt->font.r = iarray_read(r);
		bt->font.g = iarray_read(r);
		bt->font.b = iarray_read(r);
		bt->font.bold = iarray_read_float(r);
		bt->font.edge = iarray_read_float(r);
		bt->font.edge_r = iarray_read(r);
		bt->font.edge_g = iarray_read(r);
		bt->font.edge_b = iarray_read(r);
		bt->text_pos = iarray_read(r);
		bt->char_space = iarray_read(r);
		bt->line_space = iarray_read(r);
	}
	return ok && !r->error && r->pos == r->size;
}

// False, with *buffer as it was, for a number without a parts and for a
// controller's root.
bool PE_SaveParts(int parts_no, struct page **buffer)
{
	if (ain->version < 14)
		return false;
	struct parts *parts = parts_try_get(parts_no);
	if (!parts || parts_is_controller_root(parts)) {
		WARNING("SaveParts: no parts %d to save", parts_no);
		return false;
	}
	if (parts_copy_leaves_out(parts))
		WARNING("SaveParts: parts %d (component type %d) is copied without what its widget keeps",
				parts_no, parts->component_type);

	struct iarray_writer w;
	iarray_init_writer(&w, PARTS_COPY_HEADER);
	iarray_write(&w, PARTS_COPY_VERSION);
	unsigned length_pos = iarray_writer_pos(&w);
	iarray_write(&w, 0);
	unsigned sum_pos = iarray_writer_pos(&w);
	iarray_write(&w, 0);
	iarray_write(&w, parts->controller_no);
	save_parts(&w, parts, CURRENT_SAVE_VERSION);
	save_copy_values(&w, parts);
	iarray_write_at(&w, length_pos, w.size);
	int sum = 0;
	for (unsigned i = sum_pos + 1; i < w.size; i++)
		sum = parts_copy_checksum(sum, w.data[i]);
	iarray_write_at(&w, sum_pos, sum);

	if (*buffer) {
		delete_page_vars(*buffer);
		free_page(*buffer);
	}
	*buffer = iarray_to_page(&w);
	iarray_free_writer(&w);
	return true;
}

// Whether the array is one PE_SaveParts wrote, whole and unchanged; the
// reader is then at the word after the checksum.
static bool parts_copy_reader(struct iarray_reader *r, struct page *buffer)
{
	if (!buffer || buffer->type != ARRAY_PAGE || !iarray_init_reader(r, buffer, PARTS_COPY_HEADER))
		return false;
	int version = iarray_read(r);
	int length = iarray_read(r);
	int saved = iarray_read(r);
	if (r->error || version != PARTS_COPY_VERSION || length < 0 || (unsigned)length != r->size
			|| r->pos != PARTS_COPY_HEADER_WORDS)
		return false;
	int sum = 0;
	for (unsigned i = r->pos; i < r->size; i++)
		sum = parts_copy_checksum(sum, r->data[i].i);
	return sum == saved;
}

// False, with nothing changed, for an array that is not a parts, a number of
// 0 or below and a controller's number. A parts that has the number already
// is released first, as Release does it.
bool PE_LoadParts(int parts_no, struct page **buffer)
{
	if (ain->version < 14)
		return false;
	struct iarray_reader r;
	if (!parts_copy_reader(&r, *buffer)) {
		WARNING("LoadParts: the data for parts %d is not a saved parts", parts_no);
		return false;
	}
	struct parts *old = parts_no > 0 ? parts_try_get(parts_no) : NULL;
	if (parts_no <= 0 || parts_controller_index(parts_no) >= 0
			|| (old && parts_is_controller_root(old))) {
		WARNING("LoadParts: %d is not a number for a parts", parts_no);
		return false;
	}
	int controller = iarray_read(&r);
	iarray_read(&r);	// the number of the parts that was saved
	int state = iarray_read(&r);
	if (r.error || state < 0 || state >= PARTS_NR_STATES)
		return false;

	if (old)
		parts_release(parts_no);
	struct parts *parts = parts_get(parts_no);
	const int own_controller = parts->controller_no;
	const char *why = load_parts_record(&r, parts, state, CURRENT_SAVE_VERSION);
	if (!why && !load_copy_values(&r, parts))
		why = "the values after the record do not read as a parts'";
	if (why) {
		WARNING("LoadParts: parts %d not loaded (%s)", parts_no, why);
		parts_release(parts_no);
		return false;
	}
	parts->pending_parent = -1;
	parts->delegate_index = -1;
	const int link = parts->linked_to;
	parts->linked_to = parts->linked_from = -1;
	if (link > 0)
		parts_set_show_link(parts, link);
	// The record's controller is a position. The controller of the parts that
	// was saved, or the one a new parts goes to when that one is gone.
	bool there = controller == PARTS_CONTROLLER_SYSTEM_OVERLAY
		|| parts_controller_index(controller) >= 0;
	parts_place_on_controller(parts, there ? controller : own_controller);
	parts_dirty(parts);
	return true;
}

static bool parts_engine_save(struct page **buffer, bool save_hidden)
{
	// get parts into clean state first
	PE_UpdateComponent(0);

	struct iarray_writer w;
	iarray_init_writer(&w, "XPE");
	// Older engines retain their byte-for-byte v3 layout.
	int version = ain->version >= 14 ? CURRENT_SAVE_VERSION : 3;
	iarray_write(&w, version);
	if (CURRENT_SAVE_VERSION > 1)
		save_numeral_fonts(&w);

	// TODO: once the Rance 9 save format stabilizes, bump save version
	// and save unconditionally
	if (parts_multi_controller) {
		// v14: the top controller acts while none is designated.
		int active = ain->version >= 14 && ctrl_stack.active < 0
			? ctrl_stack.nr_controllers - 1
			: save_controller_no(ctrl_stack.active);
		iarray_write(&w, active);
		iarray_write(&w, ctrl_stack.nr_controllers);
	}

	unsigned count_pos = iarray_writer_pos(&w);
	iarray_write(&w, 0); // size of parts list

	unsigned count = 0;
	struct parts *parts;
	PARTS_LIST_FOREACH(parts) {
		if (!save_hidden && !parts->global.show)
			continue;
		if (!parts->want_save || parts_is_controller_root(parts))
			continue;
		save_parts(&w, parts, version);
		count++;
	}

	iarray_write_at(&w, count_pos, count);

	if (version >= 7) {
		// 編輯上表示 = 0 is set by the pactex loader, which loading does
		// not run again; without it a parts hidden in the editor would
		// show (and take the cursor) after loading. The original keeps
		// the flag in each component's own parameter block (written at
		// 0x5510ad, read at 0x551955); here the numbers follow the parts
		// list, so every parts record keeps its layout. The copy of a
		// single parts (PE_SaveParts) carries the flag as well.
		unsigned hidden_pos = iarray_writer_pos(&w);
		iarray_write(&w, 0); // size of the list
		unsigned hidden = 0;
		PARTS_LIST_FOREACH(parts) {
			if (!save_hidden && !parts->global.show)
				continue;
			if (!parts->want_save || !parts->edit_hidden || parts_is_controller_root(parts))
				continue;
			iarray_write(&w, parts->no);
			hidden++;
		}
		iarray_write_at(&w, hidden_pos, hidden);
	}

	if (version >= 8) {
		// 減算色モード (SetComponentSubColorMode, pactex 減算色模式), kept
		// like the list above: the numbers of the parts that have it.
		unsigned sub_pos = iarray_writer_pos(&w);
		iarray_write(&w, 0); // size of the list
		unsigned sub = 0;
		PARTS_LIST_FOREACH(parts) {
			if (!save_hidden && !parts->global.show)
				continue;
			if (!parts->want_save || !parts->sub_color_mode)
				continue;
			iarray_write(&w, parts->no);
			sub++;
		}
		iarray_write_at(&w, sub_pos, sub);
	}

	if (ain->version >= 14) {
		save_cg_deforms(&w, save_hidden);
		save_wheelable(&w, save_hidden);
		save_sound_names(&w, save_hidden);
		save_unique_ids(&w, save_hidden);
		save_numerals(&w, save_hidden);
		save_user_components(&w, save_hidden);
		if (!pe_v14_activity_save(&w)) {
			WARNING("activity table exceeds save limits");
			iarray_free_writer(&w);
			return false;
		}
		save_speed_up_disabled(&w, save_hidden);
	}

	// The controller ID section is the end of the save, after every list
	// (load_controller_ids takes it from there).
	if (version >= 7 && parts_multi_controller)
		save_controller_ids(&w);

	if (parts_ctrl_trace_on()) {
		unsigned all = 0, unsaved = 0, hidden = 0;
		PARTS_LIST_FOREACH(parts) {
			if (parts_is_controller_root(parts))
				continue;
			all++;
			if (!parts->want_save)
				unsaved++;
			else if (!save_hidden && !parts->global.show)
				hidden++;
		}
		NOTICE("PCTL save words=%u version=%d parts=%u records=%u not-want-save=%u hidden-left=%u "
			"controllers=%d active=%d", w.size, version, all, count, unsaved, hidden,
			ctrl_stack.nr_controllers, ctrl_stack.active);
		// What the records leave out: the parts (with a record) that have
		// it set.
		enum { UC, UCDATA, BTN, BTNOFF, BTNTEXT, CHECK, RADIO, SCROLL, LOOK, MSG, MWLINK,
			LAYOUT, SPEEDUP, PIXEL, PANEL, UID, NR_CENSUS };
		unsigned c[NR_CENSUS] = {0};
		static const struct parts_scrollbar no_scrollbar;
		PARTS_LIST_FOREACH(parts) {
			if (!parts->want_save || parts_is_controller_root(parts)
			    || (!save_hidden && !parts->global.show))
				continue;
			c[UC] += parts->user_component_name != NULL;
			c[UCDATA] += parts->nr_uc_data > 0;
			c[BTN] += parts->button_cg_name != NULL;
			c[BTNOFF] += parts->button_disabled;
			c[BTNTEXT] += parts->button_text != NULL;
			c[CHECK] += parts->checkbox != NULL;
			c[RADIO] += parts->radio_box != NULL;
			c[SCROLL] += memcmp(&parts->scrollbar, &no_scrollbar, sizeof no_scrollbar) != 0;
			c[LOOK] += parts->scrollbar_look != NULL;
			c[MSG] += parts->message != NULL;
			c[MWLINK] += parts->message_window_effect_link;
			c[LAYOUT] += parts->layout_offset.x || parts->layout_offset.y;
			c[SPEEDUP] += parts->speed_up_disabled;
			c[PIXEL] += parts->pixel_hittest;
			c[PANEL] += parts->panel.valid;
			c[UID] += parts->unique_id != 0;
		}
		NOTICE("PCTL save-census user-component=%u uc-data=%u button=%u button-disabled=%u button-text=%u "
			"checkbox=%u radio=%u scrollbar=%u scrollbar-look=%u message=%u mw-link=%u layout-offset=%u "
			"speedup-off=%u pixel-hit=%u panel=%u unique-id=%u", c[UC], c[UCDATA], c[BTN], c[BTNOFF],
			c[BTNTEXT], c[CHECK], c[RADIO], c[SCROLL], c[LOOK], c[MSG], c[MWLINK], c[LAYOUT],
			c[SPEEDUP], c[PIXEL], c[PANEL], c[UID]);
		parts_tree_trace("save");
		if (ain->version >= 14)
			pe_v14_activity_trace("save");
	}

	if (*buffer) {
		delete_page_vars(*buffer);
		free_page(*buffer);
	}
	*buffer = iarray_to_page(&w);;
	iarray_free_writer(&w);
	return true;

}

bool PE_SaveWithoutHideParts(struct page **buffer)
{
	return parts_engine_save(buffer, false);
}

bool PE_Save(struct page **buffer)
{
	return parts_engine_save(buffer, true);
}

// Diagnostics (XSYS4_PARTS_CTRL_TRACE=1): the end of a load and the tree it
// left.
static bool load_trace_end(bool ok)
{
	if (parts_ctrl_trace_on()) {
		NOTICE("PCTL load %s", ok ? "ok" : "failed");
		if (ok)
			parts_tree_trace("after-load");
		if (ok && ain->version >= 14)
			pe_v14_activity_trace("after-load");
	}
	return ok;
}

// A load refused before anything was released: the parts, the layers and
// the queued messages are as they were.
static bool load_refused(const char *why)
{
	WARNING("parts save not loaded (%s); nothing was changed", why);
	return load_trace_end(false);
}

// A load that failed after the parts were released (the port's own
// handling). Nothing of the save is kept but its layers, if any: every parts
// goes again, the layers come back as the save has them (checked before the
// release); from v14 on, the update a load ends with runs and the queued
// messages are dropped. The activity table is not touched (nothing fails
// once a save's table is in). The script is given false; the original's v14
// Load (0x540830) also returns false when its read fails (read statically).
static bool load_failed(int nr, int *ids, int active, const char *why)
{
	WARNING("parts save not loaded (%s); only the layers are left", why);
	parts_release_all();
	if (parts_multi_controller) {
		parts_controller_set_stack(nr, ids);
		if (ain->version >= 14) {
			ctrl_stack.active = -1;
			load_controller_finish(active, ids != NULL);
		} else {
			ctrl_stack.active = active;
		}
	}
	free(ids);
	if (ain->version >= 14) {
		pe_v14_message_reset();
		PE_UpdateComponent(0);
	}
	return load_trace_end(false);
}

// A numeral font: its type, its CG and twelve widths (save_numeral_fonts).
#define NUMERAL_FONT_WORDS 14
// The activity section's mark (pe_v14_activity.c); its length follows it.
#define SAVE_ACTIVITIES 0x54434150 /* "PACT" */

/*
 * What a save that cannot be one does (the port's own handling): the
 * version, the numeral font count, the layer count (0 to the most a stack
 * holds) and the layer ID section are checked before anything is released;
 * a version 0 save, written before saves had layers, is not read by a game
 * with layers. After the release, every count is at most the words left
 * (each thing counted takes one or more), a loop stops when the data ends,
 * and then the load fails: a parts record whose state is not one of its
 * three, or that has a layer's number, an animation of more frames than the
 * script can set, parents in a loop, and an optional section that does not
 * read as one. Words after the last section the reader knows are left (a
 * later build may add one) with a warning.
 */
bool PE_Load(struct page **buffer)
{
	if (parts_ctrl_trace_on()) {
		NOTICE("PCTL load begin words=%d", *buffer ? (*buffer)->nr_vars : -1);
		parts_tree_trace("before-load");
		if (ain->version >= 14)
			pe_v14_activity_trace("before-load");
	}
	if (!(*buffer)) {
		WARNING("savedata array is empty");
		return load_trace_end(false);
	}

	struct iarray_reader r;
	if (!iarray_init_reader(&r, *buffer, "XPE")) {
		WARNING("unrecognized savedata magic");
		return load_trace_end(false);
	}
	int version = iarray_read(&r);
	if (version > CURRENT_SAVE_VERSION) {
		WARNING("unrecognized savedata version");
		return load_trace_end(false);
	}
	if (r.error || version < 0)
		return load_refused("no valid version");
	if (version == 0 && parts_multi_controller)
		return load_refused("a version 0 save has no layers");

	// The parts before the release: the fonts' count, the layers.
	struct iarray_reader head = r;
	if (version > 1) {
		int nr_fonts = iarray_read(&head);
		if (head.error || nr_fonts < 0
				|| (unsigned)nr_fonts > (head.size - head.pos) / NUMERAL_FONT_WORDS)
			return load_refused("invalid numeral font count");
		head.pos += nr_fonts * NUMERAL_FONT_WORDS;
	}
	// TODO: once the Rance 9 save format stabilizes, bump save version
	// and load based on version check
	int active = -1, nr = 0;
	int *ids = NULL;
	if (parts_multi_controller) {
		active = iarray_read(&head);
		nr = iarray_read(&head);
		if (head.error || nr < 0 || nr > PARTS_CONTROLLER_STACK_MAX)
			return load_refused("invalid layer count");
		int active_id;
		int found = load_controller_ids(&head, version, nr, &ids, &active_id);
		if (found < 0)
			return load_refused("invalid layer ID section");
		if (found) {
			active = active_id;
			// The records and the optional sections end where it begins.
			r.size -= nr + 3;
		}
	}

	parts_release_all();
	// v14: the queued messages name parts, delegate indices and unique IDs
	// of the state just released; given to the script after the load they
	// would reach the loaded parts' handlers. (Whether the original's Load
	// also empties its queue is not established; its Load starts from an
	// empty manager, 0x56d870 -> 0x53d150.)
	if (ain->version >= 14)
		pe_v14_message_reset();

	if (version > 1)
		load_numeral_fonts(&r);

	if (parts_multi_controller) {
		iarray_read(&r);	// the active one and the count, read above
		iarray_read(&r);
		parts_controller_set_stack(nr, ids);
		if (ain->version >= 14)
			ctrl_stack.active = -1;	// made the loaded one below
		else
			ctrl_stack.active = active;
	}

	int nr_parts = iarray_read(&r);
	if (r.error || nr_parts < 0 || (unsigned)nr_parts > r.size - r.pos)
		return load_failed(nr, ids, active, "invalid parts count");

	for (int i = 0; i < nr_parts; i++) {
		const char *why = load_parts(&r, version);
		if (why)
			return load_failed(nr, ids, active, why);
	}
	if (!load_parents_acyclic())
		return load_failed(nr, ids, active, "parents in a loop");

	if (version >= 7) {
		// Applied once the parents are attached (parts_update_component).
		int nr_hidden = iarray_read(&r);
		if (r.error || nr_hidden < 0 || (unsigned)nr_hidden > r.size - r.pos)
			return load_failed(nr, ids, active, "invalid hidden parts list");
		for (int i = 0; i < nr_hidden; i++) {
			struct parts *parts = parts_try_get(iarray_read(&r));
			if (parts)
				parts_set_edit_hidden(parts, true);
		}
	}
	if (version >= 8) {
		int nr_sub = iarray_read(&r);
		if (r.error || nr_sub < 0 || (unsigned)nr_sub > r.size - r.pos)
			return load_failed(nr, ids, active, "invalid sub colour parts list");
		for (int i = 0; i < nr_sub; i++) {
			struct parts *parts = parts_try_get(iarray_read(&r));
			if (parts)
				parts_set_sub_color_mode(parts, true);
		}
	}
	if (r.error)
		return load_failed(nr, ids, active, "the data ends in the records");
	if (ain->version >= 14) {
		if (!load_cg_deforms(&r))
			return load_failed(nr, ids, active, "invalid CG deform section");
		if (!load_wheelable(&r))
			return load_failed(nr, ids, active, "invalid wheel flag section");
		if (!load_sound_names(&r))
			return load_failed(nr, ids, active, "invalid sound name section");
		if (!load_unique_ids(&r))
			return load_failed(nr, ids, active, "invalid unique ID section");
		if (!load_numerals(&r))
			return load_failed(nr, ids, active, "invalid numeral section");
		if (!load_user_components(&r))
			return load_failed(nr, ids, active, "invalid user component section");
		// The speed-up section, after the activity section, is read before
		// the activity table is replaced.
		struct iarray_reader ahead = r;
		if (ahead.pos + 1 < ahead.size && ahead.data[ahead.pos].i == SAVE_ACTIVITIES) {
			unsigned len = ahead.data[ahead.pos + 1].i;
			ahead.pos = len <= ahead.size - ahead.pos - 2 ? ahead.pos + 2 + len : ahead.size;
		}
		if (!load_speed_up_disabled(&ahead, false))
			return load_failed(nr, ids, active, "invalid speed-up section");
		if (!pe_v14_activity_load(&r))
			return load_failed(nr, ids, active, "invalid activity section");
		load_speed_up_disabled(&r, true);	// read above, the same words
	}
	if (r.pos < r.size)
		WARNING("parts save: %u words after the sections are not read", r.size - r.pos);
	// (the controller ID section follows the lists; it was read first)
	if (parts_multi_controller && ain->version >= 14) {
		load_controller_finish(active, ids != NULL);
		static bool warned;
		if (!ids && !warned) {
			warned = true;
			WARNING("PartsEngine save without controller IDs (written before a layer's ID "
				"became its root parts number): layer IDs the script kept from it are not valid");
		}
	}
	free(ids);

	// v14: the matrices and the add colour sums are not saved, and a child
	// is linked to its parent by the update (pending_parent). Without it a
	// child would be drawn, hit and measured at its own position, as if it
	// had no parent, until the next frame's update. Before v14 the saved
	// global position is what is drawn, as it always was.
	if (ain->version >= 14)
		PE_UpdateComponent(0);

	parts_engine_clean();
	return load_trace_end(true);
}
