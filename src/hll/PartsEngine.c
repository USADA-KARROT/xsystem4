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

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "system4/ain.h"
#include "system4/cg.h"

#include "vm/heap.h"
#include "vm/page.h"
#include "system4/string.h"
#include "asset_manager.h"
#include "parts.h"
#include "../parts/parts_internal.h"
#include "movie.h"
#include "apeg.h"
#include "hll.h"
#include "input.h"
#include <SDL.h>
#include "frame_pacing.h"
#include "gfx/gfx.h"
#include "scene.h"
#include "sprite.h"

static void PartsEngine_ModuleInit(void)
{
	PE_Init();
}

static bool pe_v14_in_update;

static void PartsEngine_ModuleFini(void)
{
	PE_Reset();
	if (ain->version >= 14) {
		// A restart can leave from inside an update (system.Reset).
		pe_v14_in_update = false;
		parts_v14_restart();
	}
}

static void PartsEngine_Update(int passed_time, bool is_skip, bool message_window_show)
{
	PE_Update(passed_time, message_window_show);
}

static void PartsEngine_Update_Pascha3PC(struct string *xxx1, struct string *xxx2, int passed_time, bool is_skip, bool message_window_show)
{
	PE_Update(passed_time, message_window_show);
}

// Oyako Rankan
static bool PartsEngine_AddDrawCutCGToPartsConstructionProcess_old(int parts_no,
		struct string *cg_name, int dx, int dy, int sx, int sy, int w, int h,
		int state)
{
	return PE_AddDrawCutCGToPartsConstructionProcess(parts_no, cg_name, dx, dy, w, h,
			sx, sy, w, h, 0, state);
}

// Oyako Rankan
static bool PartsEngine_AddCopyCutCGToPartsConstructionProcess_old(int parts_no,
		struct string *cg_name, int dx, int dy, int sx, int sy, int w, int h,
		int state)
{
	return PE_AddCopyCutCGToPartsConstructionProcess(parts_no, cg_name, dx, dy, w, h,
			sx, sy, w, h, 0, state);
}

// Rance 9: argument types changed from int to float
static void PartsEngine_SetComponentPos(int parts_no, float x, float y)
{
	PE_SetPos(parts_no, x, y);
}

// Rance 9: return type changed from int to float
static float PartsEngine_Parts_GetPartsUpperLeftPosX(int parts_no, int state)
{
	return PE_GetPartsUpperLeftPosX(parts_no, state);
}

static float PartsEngine_Parts_GetPartsUpperLeftPosY(int parts_no, int state)
{
	return PE_GetPartsUpperLeftPosY(parts_no, state);
}

// Rance 9: return type changed from int to float
static float PartsEngine_Parts_GetComponentPosX(int parts_no)
{
	return PE_GetPartsX(parts_no);
}

static float PartsEngine_GetComponentPosY(int parts_no)
{
	return PE_GetPartsY(parts_no);
}

// Rance 9: X/Y coordinate types changed from int to float
static void PartsEngine_AddComponentMotionPos(int parts_no, float begin_x, float begin_y,
		float end_x, float end_y, int begin_t, int end_t,
		struct string *curve_name)
{
	PE_AddMotionPos_curve(parts_no, begin_x, begin_y, end_x, end_y,
			begin_t, end_t, curve_name);
}

static void PartsEngine_add_construction_process(union vm_value *ints,
		union vm_value *floats, union vm_value *strings)
{
	int parts_no    = ints[0].i;
	int state       = ints[1].i;
	int command     = ints[2].i;
	int interp_type = ints[3].i;
	int sx          = ints[4].i;
	int sy          = ints[5].i;
	int sw          = ints[6].i;
	int sh          = ints[7].i;
	int dx          = ints[8].i;
	int dy          = ints[9].i;
	int dw          = ints[12].i;
	int dh          = ints[13].i;
	int r           = ints[14].i;
	int g           = ints[15].i;
	int b           = ints[16].i;
	int a           = ints[17].i;
	// int r2       = ints[18].i;
	// int g2       = ints[19].i;
	// int b2       = ints[20].i;
	int char_space  = ints[21].i;
	int line_space  = ints[22].i;
	int font_type   = ints[23].i;
	int font_size   = ints[24].i;
	int font_r      = ints[25].i;
	int font_g      = ints[26].i;
	int font_b      = ints[27].i;
	int edge_r      = ints[28].i;
	int edge_g      = ints[29].i;
	int edge_b      = ints[30].i;
	int full_size   = ints[31].i;
	float bold_weight = floats[0].f;
	float edge_weight = floats[1].f;
	struct string *text    = heap_get_string(strings[0].i);
	struct string *cg_name = heap_get_string(strings[1].i);

	switch (command) {
	case 0:  // CASConstructionProcess::SetCreate
		PE_AddCreateToPartsConstructionProcess(parts_no, dw, dh, state);
		break;
	case 1:  // CASConstructionProcess::SetCreatePixelOnly
		PE_AddCreatePixelOnlyToPartsConstructionProcess(parts_no, dw, dh, state);
		break;
	case 2:  // CASConstructionProcess::SetCreateCG
		PE_AddCreateCGToProcess(parts_no, cg_name, state);
		break;
	case 3:  // CASConstructionProcess::SetFill
		PE_AddFillToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, r, g, b, state);
		break;
	case 4:  // CASConstructionProcess::SetFillAlphaColor
		PE_AddFillAlphaColorToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, r, g, b, a, state);
		break;
	case 5:  // CASConstructionProcess::SetFillAMap
		PE_AddFillAMapToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, a, state);
		break;
	case 6:  // CASConstructionProcess::SetFillWithAlpha
		PE_AddFillWithAlphaToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, r, g, b, a, state);
		break;
	case 7:  // CASConstructionProcess::SetDrawText
		PE_AddDrawTextToPartsConstructionProcess(parts_no,
				dx, dy, text, font_type, font_size,
				font_r, font_g, font_b, bold_weight,
				edge_r, edge_g, edge_b, edge_weight,
				char_space, line_space, state);
		break;
	case 8:  // CASConstructionProcess::SetCopyText
		PE_AddCopyTextToPartsConstructionProcess(parts_no,
				dx, dy, text, font_type, font_size,
				font_r, font_g, font_b, bold_weight,
				edge_r, edge_g, edge_b, edge_weight,
				char_space, line_space, state);
		break;
	case 9:  // CASConstructionProcess::SetFillGradationHorizon
		WARNING("AddConstructProcess: FillGradationHorizon unimplemented");
		break;
	case 10:  // CASConstructionProcess::SetDrawRect
		PE_AddDrawRectToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, r, g, b, state);
		break;
	case 11:  // CASConstructionProcess::SetCutCGBlend (equal scale)
		PE_AddDrawCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, dw, dh,
				interp_type, state);
		break;
	case 12:  // CASConstructionProcess::SetCutCGCopy (equal scale)
		PE_AddCopyCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, dw, dh,
				interp_type, state);
		break;
	case 13:  // CASConstructionProcess::SetCutCGScaleBlend
		PE_AddDrawCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, sw, sh,
				interp_type, state);
		break;
	case 14:  // CASConstructionProcess::SetCutCGScaleCopy
		PE_AddCopyCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, sw, sh,
				interp_type, state);
		break;
	case 15:  // CASConstructionProcess::SetGrayFilter
		PE_AddGrayFilterToPartsConstructionProcess(parts_no,
				dx, dy, dw, dh, full_size, state);
		break;
	case 16:  // CASConstructionProcess::SetAddFilter
		WARNING("AddConstructProcess: AddFilter unimplemented");
		break;
	case 17:  // CASConstructionProcess::SetMulFilter
		WARNING("AddConstructProcess: MulFilter unimplemented");
		break;
	case 18:  // CASConstructionProcess::SetDrawLine
		WARNING("AddConstructProcess: DrawLine unimplemented");
		break;
	default:
		WARNING("AddConstructProcess: unknown command %d", command);
		break;
	}
}

// Generic dispatch function for PartsEngine operations.
// func_id selects the operation; arguments and return values are passed
// through three typed arrays (int/bool, float, string).
//
// Calling convention (from game script):
//   1. Push input values into the appropriate arrays.
//   2. Push a placeholder (0 or "") for each output slot.
//   3. Call PartsFunc; outputs are written back into the placeholder slots.
static int PartsEngine_PartsFunc(int func_id, struct page **array_int,
		struct page **array_float, struct page **array_string)
{
	int nr_ints = (array_int && *array_int) ? (*array_int)->nr_vars : 0;
	union vm_value *ints = nr_ints ? (*array_int)->values : NULL;
	int nr_floats = (array_float && *array_float) ? (*array_float)->nr_vars : 0;
	union vm_value *floats = nr_floats ? (*array_float)->values : NULL;
	int nr_strings = (array_string && *array_string) ? (*array_string)->nr_vars : 0;
	union vm_value *strings = nr_strings ? (*array_string)->values : NULL;

#define REQUIRE_INTS(n) \
	if (nr_ints != (n)) VM_ERROR("Invalid arguments for PartsFunc %d: expected %d ints, got %d", func_id, (n), nr_ints)
#define REQUIRE_FLOATS(n) \
	if (nr_floats < (n)) VM_ERROR("Invalid arguments for PartsFunc %d: expected %d floats, got %d", func_id, (n), nr_floats)
#define REQUIRE_STRINGS(n) \
	if (nr_strings < (n)) VM_ERROR("Invalid arguments for PartsFunc %d: expected %d strings, got %d", func_id, (n), nr_strings)

	switch (func_id) {
	case 0:  // void SetActiveLayer(int layer)
		REQUIRE_INTS(1);
		PE_set_active_controller(ints[0].i);
		return 1;
	case 1:  // int GetActiveLayer()
		REQUIRE_INTS(1);
		ints[0].i = PE_get_active_controller();
		return 1;
	case 2:  // int GetSystemOverlayLayer()
		REQUIRE_INTS(1);
		ints[0].i = PE_get_system_controller();
		return 1;
	case 3:  // void PauseMotion(bool pause)
		REQUIRE_INTS(1);
		PE_PauseMotion(!!ints[0].i);
		return 1;
	case 4:  // void SetWantSave(int parts_no, bool want_save)
		REQUIRE_INTS(2);
		PE_parts_set_want_save(ints[0].i, !!ints[1].i);
		return 1;
	case 6:  // bool SaveThumbnail(string filename, int reduction_factor)
		REQUIRE_INTS(2);
		REQUIRE_STRINGS(1);
		ints[1].i = PE_save_thumbnail(heap_get_string(strings[0].i), ints[0].i);
		return 1;
	case 40:  // float PARTS_GetAbsoluteX(int number)
		REQUIRE_INTS(1);
		REQUIRE_FLOATS(1);
		floats[0].f = PE_parts_get_absolute_x(ints[0].i);
		return 1;
	case 41:  // float PARTS_GetAbsoluteY(int number)
		REQUIRE_INTS(1);
		REQUIRE_FLOATS(1);
		floats[0].f = PE_parts_get_absolute_y(ints[0].i);
		return 1;
	case 42:  // int PARTS_GetAbsoluteZ(int number)
		REQUIRE_INTS(2);
		ints[1].i = PE_parts_get_absolute_z(ints[0].i);
		return 1;
	case 45:  // void PARTS_SetLockInputState(int number, bool lock)
		REQUIRE_INTS(2);
		PE_parts_set_lock_input_state(ints[0].i, !!ints[1].i);
		return 1;
	case 57:  // void AppendChild(int number, int child_number)
		REQUIRE_INTS(2);
		PE_SetParentPartsNumber(ints[1].i, ints[0].i);
		return 1;
	case 91:  // void SetLayoutBoxPadding(int parts_no, int top, int bottom, int left, int right)
		REQUIRE_INTS(5);
		PE_set_layoutbox_padding(ints[0].i, ints[1].i, ints[2].i, ints[3].i, ints[4].i);
		return 1;
	case 92:  // int GetLayoutBoxPaddingTop(int parts_no)
		REQUIRE_INTS(2);
		ints[1].i = PE_get_layoutbox_padding_top(ints[0].i);
		return 1;
	case 93:  // int GetLayoutBoxPaddingBottom(int parts_no)
		REQUIRE_INTS(2);
		ints[1].i = PE_get_layoutbox_padding_bottom(ints[0].i);
		return 1;
	case 94:  // int GetLayoutBoxPaddingLeft(int parts_no)
		REQUIRE_INTS(2);
		ints[1].i = PE_get_layoutbox_padding_left(ints[0].i);
		return 1;
	case 95:  // int GetLayoutBoxPaddingRight(int parts_no)
		REQUIRE_INTS(2);
		ints[1].i = PE_get_layoutbox_padding_right(ints[0].i);
		return 1;
	case 103:  // void GetPartsCGSurfaceArea(int parts_no, int *x, int *y, int *w, int *h, int state)
		REQUIRE_INTS(6);
		PE_GetPartsCGSurfaceArea(ints[0].i, &ints[1].i, &ints[2].i, &ints[3].i, &ints[4].i, ints[5].i);
		return 1;
	case 159:  // AddConstructProcess(ArrayInt[32], ArrayFloat[2], ArrayString[2])
		REQUIRE_INTS(32);
		REQUIRE_FLOATS(2);
		REQUIRE_STRINGS(2);
		PartsEngine_add_construction_process(ints, floats, strings);
		return 1;
	case 162:  // bool InitPartsMovie(int parts_no, int width, int height, int bg_r, int bg_g, int bg_b, int state)
		REQUIRE_INTS(8);
		ints[7].i = PE_init_parts_movie(ints[0].i, ints[1].i, ints[2].i, ints[3].i, ints[4].i, ints[5].i, ints[6].i);
		return 1;
	case 163:  // int GetMovieSprite(int parts_no, int state)
		REQUIRE_INTS(3);
		ints[2].i = PE_get_movie_sprite(ints[0].i, ints[1].i);
		return 1;
	default:
		WARNING("Unknown func_id: %d", func_id);
		return 0;
	}
#undef REQUIRE_INTS
}

/*
 * The original (0x57bdb6) stops KiwiSoundEngine's SE channel 2 (0x4998c0(2):
 * every sound playing on that SE ID is stopped and released, 0x49a9b0 ->
 * 0x4a01e0). The parts engine owns SE IDs 2 and 3 (its constructor sets
 * both up, 0x5ba980; its destructor 0x53eef0 stops both): 2 carries the
 * sounds of FLAT parts (0x5baa20 / 0x5bab20, from 0x523b70 / 0x51fa30;
 * Parts_ChangeFlatSound goes there too), 3 the buttons' sounds (0x5bac00,
 * from 0x5b7590), which keep playing. The scripts' own SEs use IDs from 5
 * up (sound::detail::InitSystemSE). This engine plays no FLAT sound, so
 * there is nothing on that channel to stop. Only the v14 executable was
 * read; older engines' originals may stop other sounds (flash, for one).
 */
static void PartsEngine_StopSoundWithoutSystemSound(void)
{
}

static void PartsEngine_PreLink(void);
static void PartsEngine_PostLink(void);

HLL_LIBRARY(PartsEngine,
	    HLL_EXPORT(_PreLink, PartsEngine_PreLink),
	    HLL_EXPORT(_PostLink, PartsEngine_PostLink),
	    // for versions without PartsEngine.Init
	    HLL_EXPORT(_ModuleInit, PartsEngine_ModuleInit),
	    HLL_EXPORT(_ModuleFini, PartsEngine_ModuleFini),
	    // Oyako Rankan
	    HLL_EXPORT(Init, PE_Init),
	    HLL_EXPORT(Update, PartsEngine_Update),
	    HLL_TODO_EXPORT(UpdateGUIController, PartsEngine_UpdateGUIController),
	    HLL_EXPORT(GetFreeSystemPartsNumber, PE_GetFreeNumber),
	    // FIXME: what is the difference?
	    HLL_EXPORT(GetFreeSystemPartsNumberNotSaved, PE_GetFreeNumber),
	    HLL_EXPORT(IsExistParts, PE_IsExist),
	    HLL_EXPORT(SetPartsCG, PE_SetPartsCG),
	    HLL_EXPORT(GetPartsCGName, PE_GetPartsCGName),
	    HLL_EXPORT(SetPartsCGSurfaceArea, PE_SetPartsCGSurfaceArea),
	    HLL_EXPORT(SetLoopCG, PE_SetLoopCG),
	    HLL_EXPORT(SetLoopCGSurfaceArea, PE_SetLoopCGSurfaceArea),
	    HLL_EXPORT(SetText, PE_SetText),
	    HLL_EXPORT(AddPartsText, PE_AddPartsText),
	    HLL_TODO_EXPORT(DeletePartsTopTextLine, PartsEngine_DeletePartsTopTextLine),
	    HLL_EXPORT(SetPartsTextSurfaceArea, PE_SetPartsTextSurfaceArea),
	    HLL_TODO_EXPORT(SetPartsTextHighlight, PartsEngine_SetPartsTextHighlight),
	    HLL_TODO_EXPORT(AddPartsTextHighlight, PartsEngine_AddPartsTextHighlight),
	    HLL_TODO_EXPORT(ClearPartsTextHighlight, PartsEngine_ClearPartsTextHighlight),
	    HLL_TODO_EXPORT(SetPartsTextCountReturn, PartsEngine_SetPartsTextCountReturn),
	    HLL_TODO_EXPORT(GetPartsTextCountReturn, PartsEngine_GetPartsTextCountReturn),
	    HLL_EXPORT(SetFont, PE_SetFont),
	    HLL_EXPORT(SetPartsFontType, PE_SetPartsFontType),
	    HLL_EXPORT(SetPartsFontSize, PE_SetPartsFontSize),
	    HLL_EXPORT(SetPartsFontColor, PE_SetPartsFontColor),
	    HLL_EXPORT(SetPartsFontBoldWeight, PE_SetPartsFontBoldWeight),
	    HLL_EXPORT(SetPartsFontEdgeColor, PE_SetPartsFontEdgeColor),
	    HLL_EXPORT(SetPartsFontEdgeWeight, PE_SetPartsFontEdgeWeight),
	    HLL_EXPORT(SetTextCharSpace, PE_SetTextCharSpace),
	    HLL_EXPORT(SetTextLineSpace, PE_SetTextLineSpace),
	    HLL_EXPORT(SetHGaugeCG, PE_SetHGaugeCG),
	    HLL_EXPORT(SetHGaugeRate, PE_SetHGaugeRate_int),
	    HLL_EXPORT(SetVGaugeCG, PE_SetVGaugeCG),
	    HLL_EXPORT(SetVGaugeRate, PE_SetVGaugeRate_int),
	    HLL_EXPORT(SetHGaugeSurfaceArea, PE_SetHGaugeSurfaceArea),
	    HLL_EXPORT(SetVGaugeSurfaceArea, PE_SetVGaugeSurfaceArea),
	    HLL_EXPORT(SetNumeralCG, PE_SetNumeralCG),
	    HLL_EXPORT(SetNumeralLinkedCGNumberWidthWidthList, PE_SetNumeralLinkedCGNumberWidthWidthList),
	    HLL_TODO_EXPORT(SetNumeralFont, PartsEngine_SetNumeralFont),
	    HLL_EXPORT(SetNumeralNumber, PE_SetNumeralNumber),
	    HLL_EXPORT(SetNumeralShowComma, PE_SetNumeralShowComma),
	    HLL_EXPORT(SetNumeralSpace, PE_SetNumeralSpace),
	    HLL_EXPORT(SetNumeralLength, PE_SetNumeralLength),
	    HLL_EXPORT(SetNumeralSurfaceArea, PE_SetNumeralSurfaceArea),
	    HLL_EXPORT(SetPartsRectangleDetectionSize, PE_SetPartsRectangleDetectionSize),
	    HLL_TODO_EXPORT(SetPartsRectangleDetectionSurfaceArea, PartsEngine_SetPartsRectangleDetectionSurfaceArea),
	    HLL_EXPORT(SetPartsCGDetectionSize, PE_SetPartsCGDetectionSize),
	    HLL_TODO_EXPORT(SetPartsCGDetectionSurfaceArea, PartsEngine_SetPartsCGDetectionSurfaceArea),
	    HLL_EXPORT(SetPartsFlash, PE_SetPartsFlash),
	    HLL_EXPORT(IsPartsFlashEnd, PE_IsPartsFlashEnd),
	    HLL_EXPORT(GetPartsFlashCurrentFrameNumber, PE_GetPartsFlashCurrentFrameNumber),
	    HLL_EXPORT(BackPartsFlashBeginFrame, PE_BackPartsFlashBeginFrame),
	    HLL_EXPORT(StepPartsFlashFinalFrame, PE_StepPartsFlashFinalFrame),
	    HLL_TODO_EXPORT(SetPartsFlashSurfaceArea, PE_SetPartsFlashSurfaceArea),
	    HLL_EXPORT(SetPartsFlashAndStop, PE_SetPartsFlashAndStop),
	    HLL_EXPORT(StopPartsFlash, PE_StopPartsFlash),
	    HLL_EXPORT(StartPartsFlash, PE_StartPartsFlash),
	    HLL_EXPORT(GoFramePartsFlash, PE_GoFramePartsFlash),
	    HLL_EXPORT(GetPartsFlashEndFrame, PE_GetPartsFlashEndFrame),
	    HLL_EXPORT(ExistsFlashFile, PE_ExistsFlashFile),
	    HLL_EXPORT(ClearPartsConstructionProcess, PE_ClearPartsConstructionProcess),
	    HLL_EXPORT(AddCreateToPartsConstructionProcess, PE_AddCreateToPartsConstructionProcess),
	    HLL_EXPORT(AddCreatePixelOnlyToPartsConstructionProcess, PE_AddCreatePixelOnlyToPartsConstructionProcess),
	    HLL_EXPORT(AddCreateCGToProcess, PE_AddCreateCGToProcess),
	    HLL_EXPORT(AddFillToPartsConstructionProcess, PE_AddFillToPartsConstructionProcess),
	    HLL_EXPORT(AddFillAlphaColorToPartsConstructionProcess, PE_AddFillAlphaColorToPartsConstructionProcess),
	    HLL_EXPORT(AddFillAMapToPartsConstructionProcess, PE_AddFillAMapToPartsConstructionProcess),
	    HLL_EXPORT(AddFillWithAlphaToPartsConstructionProcess, PE_AddFillWithAlphaToPartsConstructionProcess),
	    HLL_TODO_EXPORT(AddFillGradationHorizonToPartsConstructionProcess, PartsEngine_AddFillGradationHorizonToPartsConstructionProcess),
	    HLL_EXPORT(AddDrawRectToPartsConstructionProcess, PE_AddDrawRectToPartsConstructionProcess),
	    HLL_EXPORT(AddDrawCutCGToPartsConstructionProcess, PartsEngine_AddDrawCutCGToPartsConstructionProcess_old),
	    HLL_EXPORT(AddCopyCutCGToPartsConstructionProcess, PartsEngine_AddCopyCutCGToPartsConstructionProcess_old),
	    HLL_EXPORT(AddGrayFilterToPartsConstructionProcess, PE_AddGrayFilterToPartsConstructionProcess),
	    HLL_TODO_EXPORT(AddAddFilterToPartsConstructionProcess, PartsEngine_AddAddFilterToPartsConstructionProcess),
	    HLL_TODO_EXPORT(AddMulFilterToPartsConstructionProcess, PartsEngine_AddMulFilterToPartsConstructionProcess),
	    HLL_EXPORT(BuildPartsConstructionProcess, PE_BuildPartsConstructionProcess),
	    HLL_EXPORT(AddDrawTextToPartsConstructionProcess, PE_AddDrawTextToPartsConstructionProcess),
	    HLL_EXPORT(AddCopyTextToPartsConstructionProcess, PE_AddCopyTextToPartsConstructionProcess),
	    HLL_EXPORT(SetPartsConstructionSurfaceArea, PE_SetPartsConstructionSurfaceArea),
	    HLL_EXPORT(ReleaseParts, PE_ReleaseParts),
	    HLL_EXPORT(ReleaseAllParts, PE_ReleaseAllParts),
	    HLL_EXPORT(ReleaseAllPartsWithoutSystem, PE_ReleaseAllPartsWithoutSystem),
	    HLL_EXPORT(SetPos, PE_SetPos),
	    HLL_EXPORT(SetZ, PE_SetZ),
	    HLL_EXPORT(SetShow, PE_SetShow),
	    HLL_EXPORT(SetAlpha, PE_SetAlpha),
	    HLL_EXPORT(SetPartsDrawFilter, PE_SetPartsDrawFilter),
	    HLL_EXPORT(SetAddColor, PE_SetAddColor),
	    HLL_EXPORT(SetMultiplyColor, PE_SetMultiplyColor),
	    HLL_EXPORT(SetPassCursor, PE_SetPassCursor),
	    HLL_EXPORT(SetClickable, PE_SetClickable),
	    HLL_EXPORT(SetSpeedupRateByMessageSkip, PE_SetSpeedupRateByMessageSkip),
	    HLL_TODO_EXPORT(SetResetTimerByChangeInputStatus, PartsEngine_SetResetTimerByChangeInputStatus),
	    HLL_EXPORT(GetPartsX, PE_GetPartsX),
	    HLL_EXPORT(GetPartsY, PE_GetPartsY),
	    HLL_EXPORT(GetPartsZ, PE_GetPartsZ),
	    HLL_EXPORT(GetPartsShow, PE_GetPartsShow),
	    HLL_EXPORT(GetPartsAlpha, PE_GetPartsAlpha),
	    HLL_TODO_EXPORT(GetAddColor, PartsEngine_GetAddColor),
	    HLL_TODO_EXPORT(GetMultiplyColor, PartsEngine_GetMultiplyColor),
	    HLL_EXPORT(GetPartsPassCursor, PE_GetPartsPassCursor),
	    HLL_EXPORT(GetPartsClickable, PE_GetPartsClickable),
	    HLL_TODO_EXPORT(GetPartsSpeedupRateByMessageSkip, PartsEngine_GetPartsSpeedupRateByMessageSkip),
	    HLL_TODO_EXPORT(GetResetTimerByChangeInputStatus, PartsEngine_GetResetTimerByChangeInputStatus),
	    HLL_EXPORT(GetPartsUpperLeftPosX, PE_GetPartsUpperLeftPosX),
	    HLL_EXPORT(GetPartsUpperLeftPosY, PE_GetPartsUpperLeftPosY),
	    HLL_EXPORT(GetPartsWidth, PE_GetPartsWidth),
	    HLL_EXPORT(GetPartsHeight, PE_GetPartsHeight),
	    HLL_EXPORT(SetInputState, PE_SetInputState),
	    HLL_EXPORT(GetInputState, PE_GetInputState),
	    HLL_EXPORT(SetPartsOriginPosMode, PE_SetPartsOriginPosMode),
	    HLL_EXPORT(GetPartsOriginPosMode, PE_GetPartsOriginPosMode),
	    HLL_EXPORT(SetParentPartsNumber, PE_SetParentPartsNumber),
	    HLL_EXPORT(SetPartsGroupNumber, PE_SetPartsGroupNumber),
	    HLL_EXPORT(SetPartsGroupDecideOnCursor, PE_SetPartsGroupDecideOnCursor),
	    HLL_EXPORT(SetPartsGroupDecideClick, PE_SetPartsGroupDecideClick),
	    HLL_EXPORT(SetOnCursorShowLinkPartsNumber, PE_SetOnCursorShowLinkPartsNumber),
	    HLL_EXPORT(SetPartsMessageWindowShowLink, PE_SetPartsMessageWindowShowLink),
	    HLL_EXPORT(GetPartsMessageWindowShowLink, PE_GetPartsMessageWindowShowLink),
	    HLL_EXPORT(AddMotionPos, PE_AddMotionPos_curve),
	    HLL_EXPORT(AddMotionAlpha, PE_AddMotionAlpha_curve),
	    HLL_TODO_EXPORT(AddMotionCG, PartsEngine_AddMotionCG),
	    HLL_EXPORT(AddMotionHGaugeRate, PE_AddMotionHGaugeRate_curve),
	    HLL_EXPORT(AddMotionVGaugeRate, PE_AddMotionVGaugeRate_curve),
	    HLL_EXPORT(AddMotionNumeralNumber, PE_AddMotionNumeralNumber_curve),
	    HLL_EXPORT(AddMotionMagX, PE_AddMotionMagX_curve),
	    HLL_EXPORT(AddMotionMagY, PE_AddMotionMagY_curve),
	    HLL_EXPORT(AddMotionRotateX, PE_AddMotionRotateX_curve),
	    HLL_EXPORT(AddMotionRotateY, PE_AddMotionRotateY_curve),
	    HLL_EXPORT(AddMotionRotateZ, PE_AddMotionRotateZ_curve),
	    HLL_EXPORT(AddMotionVibrationSize, PE_AddMotionVibrationSize),
	    HLL_EXPORT(AddWholeMotionVibrationSize, PE_AddWholeMotionVibrationSize),
	    HLL_EXPORT(AddMotionSound, PE_AddMotionSound),
	    HLL_TODO_EXPORT(SetSoundNumber, PartsEngine_SetSoundNumber),
	    HLL_TODO_EXPORT(GetSoundNumber, PartsEngine_GetSoundNumber),
	    HLL_EXPORT(SetClickMissSoundNumber, PE_SetClickMissSoundNumber),
	    HLL_TODO_EXPORT(GetClickMissSoundNumber, PartsEngine_GetClickMissSoundNumber),
	    HLL_EXPORT(BeginMotion, PE_BeginMotion),
	    HLL_EXPORT(EndMotion, PE_EndMotion),
	    HLL_EXPORT(IsMotion, PE_IsMotion),
	    HLL_EXPORT(SeekEndMotion, PE_SeekEndMotion),
	    HLL_EXPORT(UpdateMotionTime, PE_UpdateMotionTime),
	    HLL_EXPORT(BeginInput, PE_BeginInput),
	    HLL_EXPORT(EndInput, PE_EndInput),
	    HLL_EXPORT(GetClickPartsNumber, PE_GetClickPartsNumber),
	    HLL_TODO_EXPORT(GetFocusPartsNumber, PartsEngine_GetFocusPartsNumber),
	    HLL_TODO_EXPORT(SetFocusPartsNumber, PartsEngine_SetFocusPartsNumber),
	    HLL_TODO_EXPORT(PushGUIController, PartsEngine_PushGUIController),
	    HLL_TODO_EXPORT(PopGUIController, PartsEngine_PopGUIController),
	    HLL_EXPORT(SetPartsMagX, PE_SetPartsMagX),
	    HLL_EXPORT(SetPartsMagY, PE_SetPartsMagY),
	    HLL_EXPORT(SetPartsRotateX, PE_SetPartsRotateX),
	    HLL_EXPORT(SetPartsRotateY, PE_SetPartsRotateY),
	    HLL_EXPORT(SetPartsRotateZ, PE_SetPartsRotateZ),
	    HLL_EXPORT(SetPartsAlphaClipperPartsNumber, PE_SetPartsAlphaClipperPartsNumber),
	    HLL_EXPORT(SetPartsPixelDecide, PE_SetPartsPixelDecide),
	    HLL_EXPORT(IsCursorIn, PE_IsCursorIn),
	    HLL_EXPORT(SetThumbnailReductionSize, PE_SetThumbnailReductionSize),
	    HLL_EXPORT(SetThumbnailMode, PE_SetThumbnailMode),
	    HLL_EXPORT(Save, PE_Save),
	    HLL_EXPORT(SaveWithoutHideParts, PE_SaveWithoutHideParts),
	    HLL_EXPORT(Load, PE_Load),
	    // Rance 9
	    HLL_EXPORT(PartsFunc, PartsEngine_PartsFunc),
	    HLL_EXPORT(Release, PE_ReleaseParts),
	    HLL_TODO_EXPORT(ReleaseAll, PartsEngine_ReleaseAll),
	    HLL_EXPORT(ReleaseAllWithoutSystem, PE_ReleaseAllWithoutSystem),
	    HLL_EXPORT(GetFreeNumber, PE_GetFreeNumber),
	    HLL_EXPORT(IsExist, PE_IsExist),
	    HLL_EXPORT(AddController, PE_AddController),
	    HLL_EXPORT(RemoveController, PE_RemoveController),
	    HLL_EXPORT(UpdateComponent, PartsEngine_Update),
	    HLL_EXPORT(Parts_SetThumbnailReductionSize, PE_SetThumbnailReductionSize),
	    HLL_EXPORT(Parts_SetThumbnailMode, PE_SetThumbnailMode),
	    HLL_EXPORT(GetClickNumber, PE_GetClickPartsNumber),
	    HLL_EXPORT(StopSoundWithoutSystemSound, PartsEngine_StopSoundWithoutSystemSound),
	    HLL_TODO_EXPORT(ReleaseActivity, PartsEngine_ReleaseActivity),
	    HLL_TODO_EXPORT(CrateActivityBinary, PartsEngine_CrateActivityBinary),
	    HLL_TODO_EXPORT(ReadActivityBinary, PartsEngine_ReadActivityBinary),
	    HLL_EXPORT(ReleaseMessage, PE_ReleaseMessage),
	    HLL_EXPORT(PopMessage, PE_PopMessage),
	    HLL_EXPORT(GetMessagePartsNumber, PE_GetMessagePartsNumber),
	    HLL_EXPORT(GetMessageDelegateIndex, PE_GetMessageDelegateIndex),
	    HLL_EXPORT(GetDelegateIndex, PE_GetDelegateIndex),
	    HLL_EXPORT(GetMessageType, PE_GetMessageType),
	    HLL_EXPORT(GetMessageVariableCount, PE_GetMessageVariableCount),
	    HLL_EXPORT(GetMessageVariableType, PE_GetMessageVariableType),
	    HLL_EXPORT(GetMessageVariableInt, PE_GetMessageVariableInt),
	    HLL_EXPORT(GetMessageVariableFloat, PE_GetMessageVariableFloat),
	    HLL_EXPORT(GetMessageVariableBool, PE_GetMessageVariableBool),
	    HLL_EXPORT(GetMessageVariableString, PE_GetMessageVariableString),
	    HLL_EXPORT(SetDelegateIndex, PE_SetDelegateIndex),
	    HLL_TODO_EXPORT(SetFocus, PartsEngine_SetFocus),
	    HLL_TODO_EXPORT(IsFocus, PartsEngine_IsFocus),
	    HLL_EXPORT(SetComponentType, PE_SetComponentType),
	    HLL_EXPORT(GetComponentType, PE_GetComponentType),
	    HLL_EXPORT(SetComponentPos, PartsEngine_SetComponentPos),
	    HLL_EXPORT(SetComponentPosZ, PE_SetZ),
	    HLL_EXPORT(GetComponentPosX, PartsEngine_Parts_GetComponentPosX),
	    HLL_EXPORT(GetComponentPosY, PartsEngine_GetComponentPosY),
	    HLL_EXPORT(GetComponentPosZ, PE_GetPartsZ),
	    HLL_EXPORT(Parts_GetPartsUpperLeftPosX, PartsEngine_Parts_GetPartsUpperLeftPosX),
	    HLL_EXPORT(Parts_GetPartsUpperLeftPosY, PartsEngine_Parts_GetPartsUpperLeftPosY),
	    HLL_EXPORT(SetComponentOriginPosMode, PE_SetPartsOriginPosMode),
	    HLL_EXPORT(GetComponentOriginPosMode, PE_GetPartsOriginPosMode),
	    HLL_TODO_EXPORT(GetComponentWidth, PartsEngine_GetComponentWidth),
	    HLL_TODO_EXPORT(GetComponentHeight, PartsEngine_GetComponentHeight),
	    HLL_EXPORT(Parts_GetPartsWidth, PE_GetPartsWidth),
	    HLL_EXPORT(Parts_GetPartsHeight, PE_GetPartsHeight),
	    HLL_EXPORT(SetComponentShow, PE_SetShow),
	    HLL_EXPORT(IsComponentShow, PE_GetPartsShow),
	    HLL_EXPORT(SetComponentMessageWindowShowLink, PE_SetPartsMessageWindowShowLink),
	    HLL_EXPORT(IsComponentMessageWindowShowLink, PE_GetPartsMessageWindowShowLink),
	    HLL_EXPORT(SetComponentAlpha, PE_SetAlpha),
	    HLL_EXPORT(GetComponentAlpha, PE_GetPartsAlpha),
	    HLL_EXPORT(SetComponentAddColor, PE_SetAddColor),
	    HLL_TODO_EXPORT(GetComponentAddColorR, PartsEngine_GetComponentAddColorR),
	    HLL_TODO_EXPORT(GetComponentAddColorG, PartsEngine_GetComponentAddColorG),
	    HLL_TODO_EXPORT(GetComponentAddColorB, PartsEngine_GetComponentAddColorB),
	    HLL_EXPORT(SetComponentSubColorMode, PE_SetSubColorMode),
	    HLL_EXPORT(IsComponentSubColorMode, PE_IsSubColorMode),
	    HLL_EXPORT(SetComponentMulColor, PE_SetMultiplyColor),
	    HLL_TODO_EXPORT(GetComponentMulColorR, PartsEngine_GetComponentMulColorR),
	    HLL_TODO_EXPORT(GetComponentMulColorG, PartsEngine_GetComponentMulColorG),
	    HLL_TODO_EXPORT(GetComponentMulColorB, PartsEngine_GetComponentMulColorB),
	    HLL_EXPORT(SetComponentDrawFilter, PE_SetPartsDrawFilter),
	    HLL_TODO_EXPORT(GetComponentDrawFilter, PartsEngine_GetComponentDrawFilter),
	    HLL_EXPORT(SetComponentMagX, PE_SetPartsMagX),
	    HLL_EXPORT(SetComponentMagY, PE_SetPartsMagY),
	    HLL_TODO_EXPORT(GetComponentMagX, PartsEngine_GetComponentMagX),
	    HLL_TODO_EXPORT(GetComponentMagY, PartsEngine_GetComponentMagY),
	    HLL_EXPORT(SetComponentRotateX, PE_SetPartsRotateX),
	    HLL_EXPORT(SetComponentRotateY, PE_SetPartsRotateY),
	    HLL_EXPORT(SetComponentRotateZ, PE_SetPartsRotateZ),
	    HLL_EXPORT(GetComponentRotateX, PE_GetPartsRotateX),
	    HLL_EXPORT(GetComponentRotateY, PE_GetPartsRotateY),
	    HLL_EXPORT(GetComponentRotateZ, PE_GetPartsRotateZ),
	    HLL_EXPORT(SetComponentMargin, PE_SetComponentMargin),
	    HLL_EXPORT(GetComponentMarginTop, PE_GetComponentMarginTop),
	    HLL_EXPORT(GetComponentMarginBottom, PE_GetComponentMarginBottom),
	    HLL_EXPORT(GetComponentMarginLeft, PE_GetComponentMarginLeft),
	    HLL_EXPORT(GetComponentMarginRight, PE_GetComponentMarginRight),
	    HLL_EXPORT(SetComponentAlphaClipper, PE_SetPartsAlphaClipperPartsNumber),
	    HLL_TODO_EXPORT(GetComponentAlphaClipper, PartsEngine_GetComponentAlphaClipper),
	    HLL_TODO_EXPORT(SetComponentTextureFilterType, PartsEngine_SetComponentTextureFilterType),
	    HLL_TODO_EXPORT(GetComponentTextureFilterType, PartsEngine_GetComponentTextureFilterType),
	    HLL_TODO_EXPORT(SetComponentMipmap, PartsEngine_SetComponentMipmap),
	    HLL_TODO_EXPORT(IsComponentMipmap, PartsEngine_IsComponentMipmap),
	    HLL_EXPORT(SetComponentSpeedupRateByMessageSkip, PE_SetSpeedupRateByMessageSkip),
	    HLL_TODO_EXPORT(GetComponentSpeedupRateByMessageSkip, PartsEngine_GetComponentSpeedupRateByMessageSkip),
	    HLL_EXPORT(AddComponentMotionPos, PartsEngine_AddComponentMotionPos),
	    HLL_EXPORT(AddComponentMotionAlpha, PE_AddMotionAlpha_curve),
	    HLL_TODO_EXPORT(AddComponentMotionCG, PartsEngine_AddComponentMotionCG),
	    HLL_TODO_EXPORT(AddComponentMotionCGTermination, PartsEngine_AddComponentMotionCGTermination),
	    HLL_EXPORT(AddComponentMotionHGaugeRate, PE_AddMotionHGaugeRate_curve),
	    HLL_EXPORT(AddComponentMotionVGaugeRate, PE_AddMotionVGaugeRate_curve),
	    HLL_EXPORT(AddComponentMotionNumeralNumber, PE_AddMotionNumeralNumber_curve),
	    HLL_EXPORT(AddComponentMotionMagX, PE_AddMotionMagX_curve),
	    HLL_EXPORT(AddComponentMotionMagY, PE_AddMotionMagY_curve),
	    HLL_EXPORT(AddComponentMotionRotateX, PE_AddMotionRotateX_curve),
	    HLL_EXPORT(AddComponentMotionRotateY, PE_AddMotionRotateY_curve),
	    HLL_EXPORT(AddComponentMotionRotateZ, PE_AddMotionRotateZ_curve),
	    HLL_EXPORT(AddComponentMotionVibrationSize, PE_AddMotionVibrationSize),
	    HLL_TODO_EXPORT(SuspendBuildView, PartsEngine_SuspendBuildView),
	    HLL_TODO_EXPORT(SuspendBuildViewAt, PartsEngine_SuspendBuildViewAt),
	    HLL_TODO_EXPORT(ResumeBuildView, PartsEngine_ResumeBuildView),
	    HLL_TODO_EXPORT(SetButtonSize, PartsEngine_SetButtonSize),
	    HLL_TODO_EXPORT(SetButtonDrag, PartsEngine_SetButtonDrag),
	    HLL_TODO_EXPORT(IsButtonDrag, PartsEngine_IsButtonDrag),
	    HLL_TODO_EXPORT(SetButtonEnable, PartsEngine_SetButtonEnable),
	    HLL_TODO_EXPORT(IsButtonEnable, PartsEngine_IsButtonEnable),
	    HLL_TODO_EXPORT(SetButtonPixelDecide, PartsEngine_SetButtonPixelDecide),
	    HLL_TODO_EXPORT(IsButtonPixelDecide, PartsEngine_IsButtonPixelDecide),
	    HLL_TODO_EXPORT(SetButtonColor, PartsEngine_SetButtonColor),
	    HLL_TODO_EXPORT(GetButtonR, PartsEngine_GetButtonR),
	    HLL_TODO_EXPORT(GetButtonG, PartsEngine_GetButtonG),
	    HLL_TODO_EXPORT(GetButtonB, PartsEngine_GetButtonB),
	    HLL_TODO_EXPORT(SetButtonFontProperty, PartsEngine_SetButtonFontProperty),
	    HLL_TODO_EXPORT(GetButtonFontProperty, PartsEngine_GetButtonFontProperty),
	    HLL_TODO_EXPORT(SetButtonOnCursorSoundNumber, PartsEngine_SetButtonOnCursorSoundNumber),
	    HLL_TODO_EXPORT(SetButtonClickSoundNumber, PartsEngine_SetButtonClickSoundNumber),
	    HLL_TODO_EXPORT(GetButtonOnCursorSoundNumber, PartsEngine_GetButtonOnCursorSoundNumber),
	    HLL_TODO_EXPORT(GetButtonClickSoundNumber, PartsEngine_GetButtonClickSoundNumber),
	    HLL_TODO_EXPORT(SetButtonCGName, PartsEngine_SetButtonCGName),
	    HLL_TODO_EXPORT(GetButtonCGName, PartsEngine_GetButtonCGName),
	    HLL_TODO_EXPORT(SetButtonText, PartsEngine_SetButtonText),
	    HLL_TODO_EXPORT(GetButtonText, PartsEngine_GetButtonText),
	    HLL_TODO_EXPORT(SetCheckBoxSize, PartsEngine_SetCheckBoxSize),
	    HLL_TODO_EXPORT(SetCheckBoxDrag, PartsEngine_SetCheckBoxDrag),
	    HLL_TODO_EXPORT(IsCheckBoxDrag, PartsEngine_IsCheckBoxDrag),
	    HLL_TODO_EXPORT(CheckBoxChecked, PartsEngine_CheckBoxChecked),
	    HLL_TODO_EXPORT(IsCheckBoxChecked, PartsEngine_IsCheckBoxChecked),
	    HLL_TODO_EXPORT(SetCheckBoxColor, PartsEngine_SetCheckBoxColor),
	    HLL_TODO_EXPORT(GetCheckBoxR, PartsEngine_GetCheckBoxR),
	    HLL_TODO_EXPORT(GetCheckBoxG, PartsEngine_GetCheckBoxG),
	    HLL_TODO_EXPORT(GetCheckBoxB, PartsEngine_GetCheckBoxB),
	    HLL_TODO_EXPORT(SetCheckBoxFontProperty, PartsEngine_SetCheckBoxFontProperty),
	    HLL_TODO_EXPORT(GetCheckBoxFontProperty, PartsEngine_GetCheckBoxFontProperty),
	    HLL_TODO_EXPORT(SetCheckBoxOnCursorSoundNumber, PartsEngine_SetCheckBoxOnCursorSoundNumber),
	    HLL_TODO_EXPORT(SetCheckBoxClickSoundNumber, PartsEngine_SetCheckBoxClickSoundNumber),
	    HLL_TODO_EXPORT(GetCheckBoxOnCursorSoundNumber, PartsEngine_GetCheckBoxOnCursorSoundNumber),
	    HLL_TODO_EXPORT(GetCheckBoxClickSoundNumber, PartsEngine_GetCheckBoxClickSoundNumber),
	    HLL_TODO_EXPORT(SetCheckBoxCGName, PartsEngine_SetCheckBoxCGName),
	    HLL_TODO_EXPORT(GetCheckBoxCGName, PartsEngine_GetCheckBoxCGName),
	    HLL_TODO_EXPORT(SetCheckBoxText, PartsEngine_SetCheckBoxText),
	    HLL_TODO_EXPORT(GetCheckBoxText, PartsEngine_GetCheckBoxText),
	    HLL_TODO_EXPORT(SetVScrollbarOnCursorSoundNumber, PartsEngine_SetVScrollbarOnCursorSoundNumber),
	    HLL_TODO_EXPORT(SetVScrollbarClickSoundNumber, PartsEngine_SetVScrollbarClickSoundNumber),
	    HLL_TODO_EXPORT(GetVScrollbarOnCursorSoundNumber, PartsEngine_GetVScrollbarOnCursorSoundNumber),
	    HLL_TODO_EXPORT(GetVScrollbarClickSoundNumber, PartsEngine_GetVScrollbarClickSoundNumber),
	    HLL_TODO_EXPORT(SetVScrollbarSize, PartsEngine_SetVScrollbarSize),
	    HLL_TODO_EXPORT(SetVScrollbarUpHeight, PartsEngine_SetVScrollbarUpHeight),
	    HLL_TODO_EXPORT(SetVScrollbarDownHeight, PartsEngine_SetVScrollbarDownHeight),
	    HLL_TODO_EXPORT(GetVScrollbarUpHeight, PartsEngine_GetVScrollbarUpHeight),
	    HLL_TODO_EXPORT(GetVScrollbarDownHeight, PartsEngine_GetVScrollbarDownHeight),
	    HLL_TODO_EXPORT(SetVScrollbarTotalSize, PartsEngine_SetVScrollbarTotalSize),
	    HLL_TODO_EXPORT(SetVScrollbarViewSize, PartsEngine_SetVScrollbarViewSize),
	    HLL_TODO_EXPORT(SetVScrollbarScrollPos, PartsEngine_SetVScrollbarScrollPos),
	    HLL_TODO_EXPORT(SetVScrollbarScrollRate, PartsEngine_SetVScrollbarScrollRate),
	    HLL_TODO_EXPORT(SetVScrollbarMoveSizeByButton, PartsEngine_SetVScrollbarMoveSizeByButton),
	    HLL_TODO_EXPORT(GetVScrollbarTotalSize, PartsEngine_GetVScrollbarTotalSize),
	    HLL_TODO_EXPORT(GetVScrollbarViewSize, PartsEngine_GetVScrollbarViewSize),
	    HLL_TODO_EXPORT(GetVScrollbarScrollPos, PartsEngine_GetVScrollbarScrollPos),
	    HLL_TODO_EXPORT(GetVScrollbarScrollRate, PartsEngine_GetVScrollbarScrollRate),
	    HLL_TODO_EXPORT(GetVScrollbarMoveSizeByButton, PartsEngine_GetVScrollbarMoveSizeByButton),
	    HLL_TODO_EXPORT(SetVScrollbarCGName, PartsEngine_SetVScrollbarCGName),
	    HLL_TODO_EXPORT(GetVScrollbarCGName, PartsEngine_GetVScrollbarCGName),
	    HLL_TODO_EXPORT(SetHScrollbarOnCursorSoundNumber, PartsEngine_SetHScrollbarOnCursorSoundNumber),
	    HLL_TODO_EXPORT(SetHScrollbarClickSoundNumber, PartsEngine_SetHScrollbarClickSoundNumber),
	    HLL_TODO_EXPORT(GetHScrollbarOnCursorSoundNumber, PartsEngine_GetHScrollbarOnCursorSoundNumber),
	    HLL_TODO_EXPORT(GetHScrollbarClickSoundNumber, PartsEngine_GetHScrollbarClickSoundNumber),
	    HLL_TODO_EXPORT(SetHScrollbarSize, PartsEngine_SetHScrollbarSize),
	    HLL_TODO_EXPORT(SetHScrollbarLeftWidth, PartsEngine_SetHScrollbarLeftWidth),
	    HLL_TODO_EXPORT(SetHScrollbarRightWidth, PartsEngine_SetHScrollbarRightWidth),
	    HLL_TODO_EXPORT(GetHScrollbarLeftWidth, PartsEngine_GetHScrollbarLeftWidth),
	    HLL_TODO_EXPORT(GetHScrollbarRightWidth, PartsEngine_GetHScrollbarRightWidth),
	    HLL_TODO_EXPORT(SetHScrollbarTotalSize, PartsEngine_SetHScrollbarTotalSize),
	    HLL_TODO_EXPORT(SetHScrollbarViewSize, PartsEngine_SetHScrollbarViewSize),
	    HLL_TODO_EXPORT(SetHScrollbarScrollPos, PartsEngine_SetHScrollbarScrollPos),
	    HLL_TODO_EXPORT(SetHScrollbarScrollRate, PartsEngine_SetHScrollbarScrollRate),
	    HLL_TODO_EXPORT(SetHScrollbarMoveSizeByButton, PartsEngine_SetHScrollbarMoveSizeByButton),
	    HLL_TODO_EXPORT(GetHScrollbarTotalSize, PartsEngine_GetHScrollbarTotalSize),
	    HLL_TODO_EXPORT(GetHScrollbarViewSize, PartsEngine_GetHScrollbarViewSize),
	    HLL_TODO_EXPORT(GetHScrollbarScrollPos, PartsEngine_GetHScrollbarScrollPos),
	    HLL_TODO_EXPORT(GetHScrollbarScrollRate, PartsEngine_GetHScrollbarScrollRate),
	    HLL_TODO_EXPORT(GetHScrollbarMoveSizeByButton, PartsEngine_GetHScrollbarMoveSizeByButton),
	    HLL_TODO_EXPORT(SetHScrollbarCGName, PartsEngine_SetHScrollbarCGName),
	    HLL_TODO_EXPORT(GetHScrollbarCGName, PartsEngine_GetHScrollbarCGName),
	    HLL_TODO_EXPORT(SetTextBoxSize, PartsEngine_SetTextBoxSize),
	    HLL_TODO_EXPORT(SetTextBoxFontProperty, PartsEngine_SetTextBoxFontProperty),
	    HLL_TODO_EXPORT(GetTextBoxFontProperty, PartsEngine_GetTextBoxFontProperty),
	    HLL_TODO_EXPORT(SetTextBoxText, PartsEngine_SetTextBoxText),
	    HLL_TODO_EXPORT(GetTextBoxText, PartsEngine_GetTextBoxText),
	    HLL_TODO_EXPORT(SetTextBoxMaxTextLength, PartsEngine_SetTextBoxMaxTextLength),
	    HLL_TODO_EXPORT(GetTextBoxMaxTextLength, PartsEngine_GetTextBoxMaxTextLength),
	    HLL_TODO_EXPORT(SetTextBoxSelectColor, PartsEngine_SetTextBoxSelectColor),
	    HLL_TODO_EXPORT(GetTextBoxSelectR, PartsEngine_GetTextBoxSelectR),
	    HLL_TODO_EXPORT(GetTextBoxSelectG, PartsEngine_GetTextBoxSelectG),
	    HLL_TODO_EXPORT(GetTextBoxSelectB, PartsEngine_GetTextBoxSelectB),
	    HLL_TODO_EXPORT(SetTextBoxCGName, PartsEngine_SetTextBoxCGName),
	    HLL_TODO_EXPORT(GetTextBoxCGName, PartsEngine_GetTextBoxCGName),
	    HLL_TODO_EXPORT(OpenTextBoxIME, PartsEngine_OpenTextBoxIME),
	    HLL_TODO_EXPORT(CloseTextBoxIME, PartsEngine_CloseTextBoxIME),
	    HLL_TODO_EXPORT(SetListBoxSize, PartsEngine_SetListBoxSize),
	    HLL_TODO_EXPORT(SetListBoxLineHeight, PartsEngine_SetListBoxLineHeight),
	    HLL_TODO_EXPORT(GetListBoxLineHeight, PartsEngine_GetListBoxLineHeight),
	    HLL_TODO_EXPORT(SetListBoxMargin, PartsEngine_SetListBoxMargin),
	    HLL_TODO_EXPORT(GetListBoxWidthMargin, PartsEngine_GetListBoxWidthMargin),
	    HLL_TODO_EXPORT(GetListBoxHeightMargin, PartsEngine_GetListBoxHeightMargin),
	    HLL_TODO_EXPORT(SetListBoxCGName, PartsEngine_SetListBoxCGName),
	    HLL_TODO_EXPORT(GetListBoxCGName, PartsEngine_GetListBoxCGName),
	    HLL_TODO_EXPORT(SetListBoxScrollPos, PartsEngine_SetListBoxScrollPos),
	    HLL_TODO_EXPORT(GetListBoxScrollPos, PartsEngine_GetListBoxScrollPos),
	    HLL_TODO_EXPORT(AddListBoxItem, PartsEngine_AddListBoxItem),
	    HLL_TODO_EXPORT(InsertListBoxItem, PartsEngine_InsertListBoxItem),
	    HLL_TODO_EXPORT(SetListBoxItem, PartsEngine_SetListBoxItem),
	    HLL_TODO_EXPORT(GetListBoxItemCount, PartsEngine_GetListBoxItemCount),
	    HLL_TODO_EXPORT(GetListBoxItem, PartsEngine_GetListBoxItem),
	    HLL_TODO_EXPORT(EraseListBoxItem, PartsEngine_EraseListBoxItem),
	    HLL_TODO_EXPORT(ClearListBoxItem, PartsEngine_ClearListBoxItem),
	    HLL_TODO_EXPORT(GetListBoxOnCursorItemIndex, PartsEngine_GetListBoxOnCursorItemIndex),
	    HLL_TODO_EXPORT(GetListBoxOnCursorItem, PartsEngine_GetListBoxOnCursorItem),
	    HLL_TODO_EXPORT(SetListBoxFontProperty, PartsEngine_SetListBoxFontProperty),
	    HLL_TODO_EXPORT(GetListBoxFontProperty, PartsEngine_GetListBoxFontProperty),
	    HLL_TODO_EXPORT(SetListBoxSelectIndex, PartsEngine_SetListBoxSelectIndex),
	    HLL_TODO_EXPORT(GetListBoxSelectIndex, PartsEngine_GetListBoxSelectIndex),
	    HLL_TODO_EXPORT(SetComboBoxSize, PartsEngine_SetComboBoxSize),
	    HLL_TODO_EXPORT(SetComboBoxTextMargin, PartsEngine_SetComboBoxTextMargin),
	    HLL_TODO_EXPORT(GetComboBoxTextWidthMargin, PartsEngine_GetComboBoxTextWidthMargin),
	    HLL_TODO_EXPORT(GetComboBoxTextHeightMargin, PartsEngine_GetComboBoxTextHeightMargin),
	    HLL_TODO_EXPORT(SetComboBoxCGName, PartsEngine_SetComboBoxCGName),
	    HLL_TODO_EXPORT(GetComboBoxCGName, PartsEngine_GetComboBoxCGName),
	    HLL_TODO_EXPORT(SetComboBoxText, PartsEngine_SetComboBoxText),
	    HLL_TODO_EXPORT(GetComboBoxText, PartsEngine_GetComboBoxText),
	    HLL_TODO_EXPORT(SetComboBoxFontProperty, PartsEngine_SetComboBoxFontProperty),
	    HLL_TODO_EXPORT(GetComboBoxFontProperty, PartsEngine_GetComboBoxFontProperty),
	    HLL_TODO_EXPORT(SetMultiTextBoxSize, PartsEngine_SetMultiTextBoxSize),
	    HLL_TODO_EXPORT(SetMultiTextBoxFontProperty, PartsEngine_SetMultiTextBoxFontProperty),
	    HLL_TODO_EXPORT(GetMultiTextBoxFontProperty, PartsEngine_GetMultiTextBoxFontProperty),
	    HLL_TODO_EXPORT(SetMultiTextBoxText, PartsEngine_SetMultiTextBoxText),
	    HLL_TODO_EXPORT(GetMultiTextBoxText, PartsEngine_GetMultiTextBoxText),
	    HLL_TODO_EXPORT(SetMultiTextBoxMaxTextLength, PartsEngine_SetMultiTextBoxMaxTextLength),
	    HLL_TODO_EXPORT(GetMultiTextBoxMaxTextLength, PartsEngine_GetMultiTextBoxMaxTextLength),
	    HLL_TODO_EXPORT(SetMultiTextBoxSelectColor, PartsEngine_SetMultiTextBoxSelectColor),
	    HLL_TODO_EXPORT(GetMultiTextBoxSelectR, PartsEngine_GetMultiTextBoxSelectR),
	    HLL_TODO_EXPORT(GetMultiTextBoxSelectG, PartsEngine_GetMultiTextBoxSelectG),
	    HLL_TODO_EXPORT(GetMultiTextBoxSelectB, PartsEngine_GetMultiTextBoxSelectB),
	    HLL_TODO_EXPORT(SetMultiTextBoxCGName, PartsEngine_SetMultiTextBoxCGName),
	    HLL_TODO_EXPORT(GetMultiTextBoxCGName, PartsEngine_GetMultiTextBoxCGName),
	    HLL_EXPORT(SetLayoutBoxLayoutType, PE_SetLayoutBoxLayoutType),
	    HLL_EXPORT(GetLayoutBoxLayoutType, PE_GetLayoutBoxLayoutType),
	    HLL_EXPORT(SetLayoutBoxReturn, PE_SetLayoutBoxReturn),
	    HLL_EXPORT(IsLayoutBoxReturn, PE_IsLayoutBoxReturn),
	    HLL_EXPORT(GetLayoutBoxReturnSize, PE_GetLayoutBoxReturnSize),
	    HLL_EXPORT(SetLayoutBoxAlign, PE_SetLayoutBoxAlign),
	    HLL_EXPORT(GetLayoutBoxAlign, PE_GetLayoutBoxAlign),
	    HLL_EXPORT(Parts_SetPartsCG, PE_SetPartsCG),
	    HLL_EXPORT(Parts_GetPartsCGName, PE_GetPartsCGName),
	    HLL_EXPORT(Parts_SetPartsCGSurfaceArea, PE_SetPartsCGSurfaceArea),
	    HLL_EXPORT(Parts_SetLoopCG, PE_SetLoopCG),
	    HLL_EXPORT(Parts_SetLoopCGSurfaceArea, PE_SetLoopCGSurfaceArea),
	    HLL_EXPORT(Parts_SetText, PE_SetText),
	    HLL_EXPORT(Parts_AddPartsText, PE_AddPartsText),
	    HLL_TODO_EXPORT(Parts_DeletePartsTopTextLine, PartsEngine_Parts_DeletePartsTopTextLine),
	    HLL_EXPORT(Parts_SetPartsTextSurfaceArea, PE_SetPartsTextSurfaceArea),
	    HLL_TODO_EXPORT(Parts_SetPartsTextHighlight, PartsEngine_Parts_SetPartsTextHighlight),
	    HLL_TODO_EXPORT(Parts_AddPartsTextHighlight, PartsEngine_Parts_AddPartsTextHighlight),
	    HLL_TODO_EXPORT(Parts_ClearPartsTextHighlight, PartsEngine_Parts_ClearPartsTextHighlight),
	    HLL_TODO_EXPORT(Parts_SetPartsTextCountReturn, PartsEngine_Parts_SetPartsTextCountReturn),
	    HLL_TODO_EXPORT(Parts_GetPartsTextCountReturn, PartsEngine_Parts_GetPartsTextCountReturn),
	    HLL_EXPORT(Parts_SetFont, PE_SetFont),
	    HLL_EXPORT(Parts_SetPartsFontType, PE_SetPartsFontType),
	    HLL_EXPORT(Parts_SetPartsFontSize, PE_SetPartsFontSize),
	    HLL_EXPORT(Parts_SetPartsFontColor, PE_SetPartsFontColor),
	    HLL_EXPORT(Parts_SetPartsFontBoldWeight, PE_SetPartsFontBoldWeight),
	    HLL_EXPORT(Parts_SetPartsFontEdgeColor, PE_SetPartsFontEdgeColor),
	    HLL_EXPORT(Parts_SetPartsFontEdgeWeight, PE_SetPartsFontEdgeWeight),
	    HLL_EXPORT(Parts_SetTextCharSpace, PE_SetTextCharSpace),
	    HLL_EXPORT(Parts_SetTextLineSpace, PE_SetTextLineSpace),
	    HLL_EXPORT(Parts_SetHGaugeCG, PE_SetHGaugeCG),
	    HLL_EXPORT(Parts_SetHGaugeRate, PE_SetHGaugeRate),
	    HLL_EXPORT(Parts_SetVGaugeCG, PE_SetVGaugeCG),
	    HLL_EXPORT(Parts_SetVGaugeRate, PE_SetVGaugeRate),
	    HLL_EXPORT(Parts_SetHGaugeSurfaceArea, PE_SetHGaugeSurfaceArea),
	    HLL_EXPORT(Parts_SetVGaugeSurfaceArea, PE_SetVGaugeSurfaceArea),
	    HLL_EXPORT(Parts_SetNumeralCG, PE_SetNumeralCG),
	    HLL_EXPORT(Parts_SetNumeralLinkedCGNumberWidthWidthList, PE_SetNumeralLinkedCGNumberWidthWidthList),
	    HLL_TODO_EXPORT(Parts_SetNumeralFont, PartsEngine_Parts_SetNumeralFont),
	    HLL_EXPORT(Parts_SetNumeralNumber, PE_SetNumeralNumber),
	    HLL_EXPORT(Parts_SetNumeralShowComma, PE_SetNumeralShowComma),
	    HLL_EXPORT(Parts_SetNumeralSpace, PE_SetNumeralSpace),
	    HLL_EXPORT(Parts_SetNumeralLength, PE_SetNumeralLength),
	    HLL_EXPORT(Parts_SetNumeralSurfaceArea, PE_SetNumeralSurfaceArea),
	    HLL_EXPORT(Parts_SetPartsRectangleDetectionSize, PE_SetPartsRectangleDetectionSize),
	    HLL_TODO_EXPORT(Parts_SetPartsRectangleDetectionSurfaceArea, PartsEngine_Parts_SetPartsRectangleDetectionSurfaceArea),
	    HLL_EXPORT(Parts_SetPartsCGDetectionSize, PE_SetPartsCGDetectionSize),
	    HLL_TODO_EXPORT(Parts_SetPartsCGDetectionSurfaceArea, PartsEngine_Parts_SetPartsCGDetectionSurfaceArea),
	    HLL_EXPORT(Parts_SetPartsFlat, PE_SetPartsFlat),
	    HLL_EXPORT(Parts_IsPartsFlatEnd, PE_IsPartsFlatEnd),
	    HLL_EXPORT(Parts_GetPartsFlatCurrentFrameNumber, PE_GetPartsFlatCurrentFrameNumber),
	    HLL_EXPORT(Parts_BackPartsFlatBeginFrame, PE_BackPartsFlatBeginFrame),
	    HLL_EXPORT(Parts_StepPartsFlatFinalFrame, PE_StepPartsFlatFinalFrame),
	    HLL_EXPORT(Parts_SetPartsFlatSurfaceArea, PE_SetPartsFlatSurfaceArea),
	    HLL_EXPORT(Parts_SetPartsFlatAndStop, PE_SetPartsFlatAndStop),
	    HLL_EXPORT(Parts_StopPartsFlat, PE_StopPartsFlat),
	    HLL_EXPORT(Parts_StartPartsFlat, PE_StartPartsFlat),
	    HLL_EXPORT(Parts_GoFramePartsFlat, PE_GoFramePartsFlat),
	    HLL_EXPORT(Parts_GetPartsFlatEndFrame, PE_GetPartsFlatEndFrame),
	    HLL_EXPORT(Parts_ExistsFlatFile, PE_ExistsFlatFile),
	    HLL_TODO_EXPORT(Parts_GetPartsFlatDataInfo, PartsEngine_Parts_GetPartsFlatDataInfo),
	    HLL_TODO_EXPORT(Parts_ChangeFlatCG, PartsEngine_Parts_ChangeFlatCG),
	    HLL_TODO_EXPORT(Parts_ChangeFlatSound, PartsEngine_Parts_ChangeFlatSound),
	    HLL_EXPORT(Parts_ClearPartsConstructionProcess, PE_ClearPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddCreateToPartsConstructionProcess, PE_AddCreateToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddCreatePixelOnlyToPartsConstructionProcess, PE_AddCreatePixelOnlyToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddCreateCGToProcess, PE_AddCreateCGToProcess),
	    HLL_EXPORT(Parts_AddFillToPartsConstructionProcess, PE_AddFillToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddFillAlphaColorToPartsConstructionProcess, PE_AddFillAlphaColorToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddFillAMapToPartsConstructionProcess, PE_AddFillAMapToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddFillWithAlphaToPartsConstructionProcess, PE_AddFillWithAlphaToPartsConstructionProcess),
	    HLL_TODO_EXPORT(Parts_AddFillGradationHorizonToPartsConstructionProcess, PartsEngine_Parts_AddFillGradationHorizonToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddDrawRectToPartsConstructionProcess, PE_AddDrawRectToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddDrawCutCGToPartsConstructionProcess, PE_AddDrawCutCGToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddCopyCutCGToPartsConstructionProcess, PE_AddCopyCutCGToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddGrayFilterToPartsConstructionProcess, PE_AddGrayFilterToPartsConstructionProcess),
	    HLL_TODO_EXPORT(Parts_AddAddFilterToPartsConstructionProcess, PartsEngine_Parts_AddAddFilterToPartsConstructionProcess),
	    HLL_TODO_EXPORT(Parts_AddMulFilterToPartsConstructionProcess, PartsEngine_Parts_AddMulFilterToPartsConstructionProcess),
	    HLL_TODO_EXPORT(Parts_AddDrawLineToPartsConstructionProcess, PartsEngine_Parts_AddDrawLineToPartsConstructionProcess),
	    HLL_EXPORT(Parts_BuildPartsConstructionProcess, PE_BuildPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddDrawTextToPartsConstructionProcess, PE_AddDrawTextToPartsConstructionProcess),
	    HLL_EXPORT(Parts_AddCopyTextToPartsConstructionProcess, PE_AddCopyTextToPartsConstructionProcess),
	    HLL_EXPORT(Parts_SetPartsConstructionSurfaceArea, PE_SetPartsConstructionSurfaceArea),
	    HLL_EXPORT(Parts_CreateParts3DLayerPluginID, PE_CreateParts3DLayerPluginID),
	    HLL_EXPORT(Parts_GetParts3DLayerPluginID, PE_GetParts3DLayerPluginID),
	    HLL_EXPORT(Parts_ReleaseParts3DLayerPluginID, PE_ReleaseParts3DLayerPluginID),
	    HLL_EXPORT(Parts_SetPassCursor, PE_SetPassCursor),
	    HLL_EXPORT(Parts_SetClickable, PE_SetClickable),
	    HLL_TODO_EXPORT(Parts_SetResetTimerByChangeInputStatus, PartsEngine_Parts_SetResetTimerByChangeInputStatus),
	    HLL_EXPORT(Parts_SetDrag, PE_SetDrag),
	    HLL_EXPORT(Parts_SetParentPartsNumber, PE_SetParentPartsNumber),
	    HLL_EXPORT(Parts_SetInputState, PE_SetInputState),
	    HLL_EXPORT(Parts_SetOnCursorShowLinkPartsNumber, PE_SetOnCursorShowLinkPartsNumber),
	    HLL_TODO_EXPORT(Parts_SetSoundNumber, PartsEngine_Parts_SetSoundNumber),
	    HLL_EXPORT(Parts_SetPartsPixelDecide, PE_SetPartsPixelDecide),
	    HLL_EXPORT(Parts_GetPartsPassCursor, PE_GetPartsPassCursor),
	    HLL_EXPORT(Parts_GetPartsClickable, PE_GetPartsClickable),
	    HLL_TODO_EXPORT(Parts_GetResetTimerByChangeInputStatus, PartsEngine_Parts_GetResetTimerByChangeInputStatus),
	    HLL_TODO_EXPORT(Parts_GetPartsDrag, PartsEngine_Parts_GetPartsDrag),
	    HLL_TODO_EXPORT(Parts_GetParentPartsNumber, PartsEngine_Parts_GetParentPartsNumber),
	    HLL_EXPORT(Parts_GetInputState, PE_GetInputState),
	    HLL_TODO_EXPORT(Parts_GetOnCursorShowLinkPartsNumber, PartsEngine_Parts_GetOnCursorShowLinkPartsNumber),
	    HLL_TODO_EXPORT(Parts_GetSoundNumber, PartsEngine_Parts_GetSoundNumber),
	    HLL_TODO_EXPORT(Parts_IsPartsPixelDecide, PartsEngine_Parts_IsPartsPixelDecide),
	    HLL_EXPORT(Parts_IsCursorIn, PE_IsCursorIn),
	    HLL_TODO_EXPORT(SaveParts, PartsEngine_SaveParts),
	    HLL_TODO_EXPORT(LoadParts, PartsEngine_LoadParts)
	    );

static struct ain_hll_function *get_fun(int libno, const char *name)
{
	int fno = ain_get_library_function(ain, libno, name);
	return fno >= 0 ? &ain->libraries[libno].functions[fno] : NULL;
}

// v14 returns the CG name directly; the legacy API writes an out parameter.
static struct string *PE_v14_GetPartsCGName(int parts_no, int state)
{
	struct string *name = NULL;
	PE_GetPartsCGName(parts_no, &name, state);
	return name ? name : string_ref(&EMPTY_STRING);
}

static void parts_link_cg_name_getter(int libno, const char *name)
{
	struct ain_hll_function *fun = get_fun(libno, name);
	if (fun && fun->return_type.data == AIN_STRING
			&& fun->nr_arguments == 2 && fun->arguments
			&& fun->arguments[0].type.data == AIN_INT
			&& fun->arguments[1].type.data == AIN_INT) {
		static_library_replace(&lib_PartsEngine, name, PE_v14_GetPartsCGName);
	}
}

// Append ints to a v14 wrap<array<int>> out-parameter: the caller's array
// slot (or a wrap box holding it).
void pe_v14_append_int_list(int out_slot, const struct page *list)
{
	if (!list || !list->nr_vars || !page_index_valid(out_slot) || !heap[out_slot].page)
		return;
	int array_slot = -1;
	struct page *p = heap[out_slot].page;
	if (p->type == ARRAY_PAGE)
		array_slot = out_slot;
	else if (p->type == STRUCT_PAGE && p->index == -1 && p->nr_vars >= 1
			&& page_index_valid(p->values[0].i))
		array_slot = p->values[0].i; // wrap box
	if (array_slot <= 0)
		return;
	struct page *dst = heap[array_slot].page;
	for (int i = 0; i < list->nr_vars; i++)
		dst = array_pushback(dst, list->values[i], AIN_ARRAY_INT, -1);
	heap_set_page(array_slot, dst);
}

// v14 (Dohna Dohna) declares:
//   void RemoveController(wrap<array<int>> EraseNumberList, int Index);
// The wrap argument arrives from the FFI as an int heap slot, not the
// page** the legacy 'ref array<int>' declaration produces. Calling the
// legacy implementation with that cif dereferences a garbage pointer.
// The out-list is the caller's array<int> (EraseLayer's delegateIndexList,
// created empty by X_A_INIT). EraseLayer passes it straight on to
// CPartsMessageManager@ReleaseFunctionSetList, which fires the DeletedEvent
// of every erased parts (the CParts wrappers detach, user components are
// released) and frees their function sets; an empty list left stale
// wrappers behind, and a scene opened a second time reused them.
static void PE_v14_RemoveController(int erase_slot, int index)
{
	struct page *list = NULL;
	PE_RemoveController(&list, index);
	pe_v14_append_int_list(erase_slot, list);
	if (list) {
		delete_page_vars(list);
		free_page(list);
	}
}

// v14: Save/SaveWithoutHideParts/Load are declared with a wrap<array<int>>
// first argument, which the FFI passes as an int heap slot — not the page**
// the legacy declarations produce. The caller owns an array<int>, which
// may initially have no elements after X_A_INIT 0, or no page at all.
// The original writes the save into that array object (0x589535 ->
// 0x59b580 -> 0x5405a0), so saving replaces the page in the caller's slot;
// no replacement slot is needed. Loading reads the page of that slot.
// An array with no elements (or no page) is no save, so loading fails
// before anything is released. A one-slot wrap box (a struct page
// without a struct number) is read through its inner slot. Saving
// allocates a new inner slot only when the box does not have one.
// The box then owns that inner slot's reference.
static int pe_v14_save_slot(int slot, bool make)
{
	if (slot <= 0 || (size_t)slot >= heap_size || heap[slot].type != VM_PAGE)
		return -1;
	struct page *page = heap[slot].page;
	if (!page || page->type == ARRAY_PAGE)
		return slot;
	if (page->type != STRUCT_PAGE || page->index != -1 || page->nr_vars != 1)
		return -1;
	int inner = page->values[0].i;
	if (inner > 0 && (size_t)inner < heap_size && heap[inner].type == VM_PAGE
	    && (!heap[inner].page || heap[inner].page->type == ARRAY_PAGE))
		return inner;
	if (!make || inner > 0)
		return -1;
	inner = heap_alloc_slot(VM_PAGE);
	wrap_set_slot(slot, 0, inner);
	heap_unref(inner);	// the box holds the only reference
	return inner;
}

// Puts a new image into the array object of a slot pe_v14_save_slot gave.
static void pe_v14_replace_image(int slot, struct page *image)
{
	struct page *old = heap[slot].page;
	heap_set_page(slot, image);
	if (old) {
		delete_page_vars(old);
		free_page(old);
	}
}

static bool pe_save_to_wrap(int buf_slot, bool (*save)(struct page **))
{
	if (ain->version < 14) {
		// Older callers replace the box's reference on success. The box
		// owns the previous reference until the new image is installed.
		struct page *image = NULL;
		if (!save(&image))
			return false;
		int inner = heap_alloc_page(image);
		wrap_set_slot(buf_slot, 0, inner);
		heap_unref(inner);
		return true;
	}
	int slot = pe_v14_save_slot(buf_slot, true);
	if (slot < 0) {
		WARNING("PartsEngine save: argument %d is not an array", buf_slot);
		return false;
	}
	struct page *buf = NULL;
	if (!save(&buf))
		return false;
	pe_v14_replace_image(slot, buf);
	return true;
}

static bool PE_v14_Save(int buf_slot)
{
	return pe_save_to_wrap(buf_slot, PE_Save);
}

static bool PE_v14_SaveWithoutHideParts(int buf_slot)
{
	return pe_save_to_wrap(buf_slot, PE_SaveWithoutHideParts);
}

static bool PE_v14_Load(int buf_slot)
{
	if (ain->version < 14) {
		struct page *buf = wrap_get_page(buf_slot, 0);
		return PE_Load(&buf);
	}
	int slot = pe_v14_save_slot(buf_slot, false);
	struct page *buf = slot > 0 ? heap[slot].page : NULL;
	if (buf && !buf->nr_vars)
		buf = NULL;
	return PE_Load(&buf);
}

// bool SaveParts(int Number, wrap<array<int>> SaveDataBuffer) and
// bool LoadParts(int Number, wrap<array<int>> SaveDataBuffer): one parts in
// the caller's array (PE_SaveParts). A failed save leaves the array alone.
static bool PE_v14_SaveParts(int number, int buf_slot)
{
	if (ain->version < 14)
		return false;
	int slot = pe_v14_save_slot(buf_slot, true);
	if (slot < 0) {
		WARNING("SaveParts: argument %d is not an array", buf_slot);
		return false;
	}
	struct page *buf = NULL;
	if (!PE_SaveParts(number, &buf))
		return false;
	pe_v14_replace_image(slot, buf);
	return true;
}

static bool PE_v14_LoadParts(int number, int buf_slot)
{
	if (ain->version < 14)
		return false;
	int slot = pe_v14_save_slot(buf_slot, false);
	struct page *buf = slot > 0 ? heap[slot].page : NULL;
	return PE_LoadParts(number, &buf);
}

// v14 declares: void UpdateComponent(int PassedTime, int ScaledPassedTime,
// bool MessageWindowShow, float MessageWindowMulColorRate,
// float MessageWindowAlphaRate). view::detail::View_Update calls it first in
// every frame with the game's passed time, so the parts advance here, once
// per frame; SystemService.UpdateView then presents the frame without
// advancing them again (frame_pacing.h).
// Fork-verified semantics: reentrancy guard (PE_Update can trigger VM
// callbacks that call UpdateComponent again). When UpdateView is not
// presenting (View_Update leaves it out while the ADV engine skips, or the
// game never calls it), present here, at most every 16 ms.
// The two rates are g_AFConfig's brightness and opacity of the message
// window (parts::detail::Update); 0x57bb82 hands them down to the update of
// every parts (0x53c490). A reentrant call sets them as well.
static void PE_v14_UpdateComponent(int passed_time, int scaled_passed_time,
		bool message_window_show, float mul_color_rate, float alpha_rate)
{
	parts_set_message_window_rates(mul_color_rate, alpha_rate);
	if (pe_v14_in_update) {
		handle_events();
		// Parts movies follow their clock here too (no VM callbacks).
		PE_update_parts_movies();
		PE_UpdateComponent(passed_time);
		return;
	}
	pe_v14_in_update = true;
	handle_events();
	sprite_call_plugins();
	PE_UpdateMotionTime(passed_time, false);
	PE_update_parts_movies();
	PE_UpdateScaled(passed_time, scaled_passed_time, message_window_show);
	frame_pacing_parts_updated();
	if (!frame_pacing_update_view_presents()) {
		static uint32_t last_render_ms = 0;
		uint32_t now_ms = SDL_GetTicks();
		if (now_ms - last_render_ms >= 16) {
			scene_render();
			gfx_swap();
			last_render_ms = now_ms;
		}
	}
	pe_v14_in_update = false;
}
enum v14_cp_type {
	V14_CP_CREATE = 0,
	V14_CP_CREATE_PIXEL_ONLY = 1,
	V14_CP_CREATE_CG = 2,
	V14_CP_FILL = 3,
	V14_CP_FILL_ALPHA_COLOR = 4,
	V14_CP_FILL_AMAP = 5,
	V14_CP_FILL_WITH_ALPHA = 6,
	V14_CP_DRAW_TEXT = 7,
	V14_CP_COPY_TEXT = 8,
	V14_CP_FILL_GRADATION_HORIZON = 9,
	V14_CP_DRAW_RECT = 10,
	V14_CP_CUT_CG_BLEND = 11,
	V14_CP_CUT_CG_COPY = 12,
	V14_CP_CUT_CG_SCALE_BLEND = 13,
	V14_CP_CUT_CG_SCALE_COPY = 14,
	V14_CP_GRAY_FILTER = 15,
	V14_CP_ADD_FILTER = 16,
	V14_CP_MUL_FILTER = 17,
	V14_CP_DRAW_LINE = 18,
	V14_CP_CUT_CG_ALPHA_BLEND = 19,
	V14_CP_CUT_CG_SCALE_ALPHA_BLEND = 20,
	V14_CP_CUT_CG_ONLY_ALPHA = 21,
	V14_CP_CUT_CG_SCALE_ONLY_ALPHA = 22,
	V14_CP_ALPHA_BLEND_TEXT = 23,
	V14_CP_ONLY_ALPHA_TEXT = 24,
	V14_CP_MUL_AMAP_GRADATION_HORIZON = 25,
	V14_CP_MUL_AMAP_GRADATION_VERTICAL = 26,
	V14_CP_HBLUR_FILTER = 27,
	V14_CP_VBLUR_FILTER = 28,
	V14_CP_CG_BLEND = 29,
	V14_CP_DRAW_LINE_WITH_ALPHA = 30,
	V14_CP_DRAW_CIRCLE_AMAP = 52,
	V14_CP_DRAW_CIRCLE_ALPHA_BLEND_IN_RECT = 57,
	V14_CP_FILL_POLYGON_ALPHA_BLEND = 97,
	V14_CP_FILL_CIRCLE_AMAP = 102,
	V14_CP_FILL_CIRCLE_AMAP_IN_RECT = 103,
	V14_CP_FILL_CIRCLE_ALPHA_BLEND = 106,
	V14_CP_FILL_CIRCLE_ALPHA_BLEND_IN_RECT = 107,
	V14_CP_FILL_PIE_IN_RECT = 121,
	V14_CP_TILE_CG_COPY = 129,
};

/*
 * wrap_get_backing_array — extract the backing ARRAY_PAGE from a wrap<array<T>> slot.
 *
 * In v14, wrap<array<T>> may be:
 *   (a) A simple wrap container: member[0] → inner slot → ARRAY_PAGE
 *   (b) An IArray<T> implementation class (STRUCT_PAGE with ~40 members):
 *       the backing array is stored in a member of AIN array type.
 *
 * This function handles both cases by:
 *   1. Checking if the slot directly holds an ARRAY_PAGE
 *   2. Trying the simple wrap path (member[0])
 *   3. Using the AIN struct definition to find the array-type member
 *   4. Falling back to scanning for the first ARRAY_PAGE member
 */
static struct page *wrap_get_backing_array(int slot)
{
	if (slot < 0 || (size_t)slot >= heap_size) return NULL;
	if (heap[slot].type != VM_PAGE || !heap[slot].page) return NULL;
	struct page *p = heap[slot].page;

	// Case 1: slot directly holds an ARRAY_PAGE
	if (p->type == ARRAY_PAGE)
		return p;

	// Case 2: simple wrap — member[0] is inner slot pointing to ARRAY_PAGE
	if (p->nr_vars > 0) {
		int inner = p->values[0].i;
		if (inner > 0 && (size_t)inner < heap_size
		    && heap[inner].type == VM_PAGE && heap[inner].page
		    && heap[inner].page->type == ARRAY_PAGE)
			return heap[inner].page;
	}

	// Case 3: IArray class — use AIN struct definition to find array member
	if (p->type == STRUCT_PAGE && p->index >= 0
	    && ain && p->index < ain->nr_structures) {
		struct ain_struct *st = &ain->structures[p->index];
		for (int k = 0; k < st->nr_members && k < p->nr_vars; k++) {
			switch (st->members[k].type.data) {
			case AIN_ARRAY_TYPE:
			case AIN_ARRAY: {
				int v = p->values[k].i;
				if (v > 0 && (size_t)v < heap_size
				    && heap[v].type == VM_PAGE && heap[v].page
				    && heap[v].page->type == ARRAY_PAGE)
					return heap[v].page;
				break;
			}
			default:
				break;
			}
		}
	}

	// Case 4: fallback — scan all members for first ARRAY_PAGE
	if (p->type == STRUCT_PAGE) {
		for (int k = 0; k < p->nr_vars; k++) {
			int v = p->values[k].i;
			if (v > 0 && (size_t)v < heap_size
			    && heap[v].type == VM_PAGE && heap[v].page
			    && heap[v].page->type == ARRAY_PAGE)
				return heap[v].page;
		}
	}

	return NULL;
}

/* The rectangle of the fills (commands 3 to 6): the whole surface with 全體,
 * which the native HLL stores as ArrayInt[30] != 0 (0x59aab4), and 先矩形
 * X,Y,W,H otherwise, where a negative size extends the other way (0x5abed0).
 * The whole surface is a rectangle no surface is larger than; drawing clips
 * it. The original fails a step whose rectangle is empty (0x5abde0) and skips
 * the steps after it; here such a fill draws nothing and the rest are run. */
#define V14_CP_WHOLE 16384
static void v14_cp_fill_rect(struct page *ints, int *x, int *y, int *w, int *h)
{
	if (ints->nr_vars > 30 && ints->values[30].i) {
		*x = 0;
		*y = 0;
		*w = V14_CP_WHOLE;
		*h = V14_CP_WHOLE;
		return;
	}
	if (*w < 0) {
		*x += *w;
		*w = -*w;
	}
	if (*h < 0) {
		*y += *h;
		*h = -*h;
	}
}

/* The font of the text commands (7, 8, 23, 24), as the native HLL reads it
 * (0x59a92b..0x59a9c9): ArrayInt[22] the type, [23] the size, [24..26] the
 * colour, [27..29] the edge colour, [20] and [21] the character and line
 * spacing; ArrayFloat[0] the weight, [1] the edge. */
static void v14_cp_add_text(int parts_no, int cmd, struct page *ints, int wf_slot,
		int x, int y, struct string *text, int state)
{
#define V14_CP_INT(n, def) (ints->nr_vars > (n) ? ints->values[n].i : (def))
	struct page *floats = wrap_get_backing_array(wf_slot);
	float bold_weight = (floats && floats->nr_vars > 0) ? floats->values[0].f : 0.0f;
	float edge_weight = (floats && floats->nr_vars > 1) ? floats->values[1].f : 0.0f;
	(cmd == V14_CP_COPY_TEXT ? PE_AddCopyTextToPartsConstructionProcess
			: cmd == V14_CP_ALPHA_BLEND_TEXT ? PE_AddAlphaBlendTextToPartsConstructionProcess
			: cmd == V14_CP_ONLY_ALPHA_TEXT ? PE_AddOnlyAlphaTextToPartsConstructionProcess
			: PE_AddDrawTextToPartsConstructionProcess)(
		parts_no, x, y, text, V14_CP_INT(22, 0), V14_CP_INT(23, 16),
		V14_CP_INT(24, 0), V14_CP_INT(25, 0), V14_CP_INT(26, 0), bold_weight,
		V14_CP_INT(27, 0), V14_CP_INT(28, 0), V14_CP_INT(29, 0), edge_weight,
		V14_CP_INT(20, 0), V14_CP_INT(21, 0), state);
#undef V14_CP_INT
}

/* PartsEngine.AddPartsConstructionProcess (case 840 -> 0x59a730) copies
 * ArrayInt 0..39 into a step whose command is the executor's (0x4fa1d0,
 * table 0x4fb7d8; each handler's error message names it as
 * CASConstructionProcess's Set method does). Of the 133 commands the ones
 * below have an operation here, and several only an approximation: 9, 18,
 * 30 and 57 fill a rectangle, 10 draws a one-pixel frame whatever the line
 * width and rounding; the filters 15 to 17 and every other command add
 * nothing.
 * The step's other fields, as 0x59a730 copies them: ArrayInt[16..19] 色２
 * (+0x44..+0x50), [30] 全體 (+0xc4, != 0), [31] ブラー (+0x54), [32] and [33]
 * 半径 (+0xc8, +0xcc), [34] 線の幅 (+0xd0), [36] 丸め (+0xd5, != 0), [37]
 * 回転角度 (+0xd8), [38] and [39] 開始角度 and 移動角度 (+0xdc, +0xe0);
 * ArrayPos is copied int by int (0x59ab62), x0, y0, x1, y1, ...
 *   - 25 / 26 multiply the alpha by a gradation between 色１.A and 色２.A
 *     over the rows / columns (0x4ff740 / 0x4ff8d0), 27 / 28 blur along the
 *     rows / columns by ブラー (0x4ffa60 / 0x4ffba0): construction.c.
 *   - 29 blends the whole CG at 先矩形 X,Y (0x4ffce0 -> 0x5aca90 with the
 *     CG's own size, 0x5ab9b0): command 11's operation with that size. Its
 *     blend (0x491c10) moves each colour by (alpha >> 1) / 128 and leaves the
 *     surface's alpha; the operation here blends by alpha / 255, and leaves
 *     the alpha only where it was 255.
 *   - 97 fills ArrayPos's polygon, 106 a disc of 半径[0] around 先矩形 X,Y,
 *     both blended; 102 writes the disc's alpha (0x506610, 0x507d60,
 *     0x507640). A polygon with 丸め or a rotation adds nothing.
 *   - 103 and 107 are the discs of 102 and 106 fitted to 先矩形 (the
 *     diameter the larger of W and H), 121 a sector of the ellipse inside
 *     先矩形 from [38] over [39] degrees that takes 色１ and its alpha
 *     (0x507790, 0x507f80, 0x5092a0): construction.c. Only under a v14
 *     AIN, where this HLL is bound.
 *   - 52 writes the alpha of a ring of that radius, 線の幅 wide (0x502570).
 *   - 129 tiles the CG over the rectangle (0x50a220).
 *   - 7, 8, 23 and 24 draw the text (先矩形 X,Y) one character's cell after
 *     the other and differ in how a cell is put on the surface: blended,
 *     copied, blended with the alpha raised to the text's (0x494420), only
 *     the alpha copied (0x494270): construction.c. No script of the game
 *     calls 24. */
static void PartsEngine_AddPartsConstructionProcess(int parts_no, int wi_slot, int wf_slot, int ws_slot, int wp_slot, int state)
{
	struct page *ints = wrap_get_backing_array(wi_slot);
	if (!ints || ints->nr_vars < 1) {
		return;
	}
	// Sanity check: ints[0] (command) should be 0-200 range
	if (ints->values[0].i > 200 || ints->values[0].i < 0) {
		return;
	}

	int cmd = ints->values[0].i;
#define V14_CP_INT(n, def) (ints->nr_vars > (n) ? ints->values[n].i : (def))

	// Trace: dump ints array for debugging Construction
	{
		static int apt = 0;
		if (apt < 5 && 0) { // disabled trace
			WARNING("AddCP: parts=%d cmd=%d nr_vars=%d vals=[", parts_no, cmd, ints->nr_vars);
			for (int _j = 0; _j < ints->nr_vars && _j < 16; _j++)
				WARNING("  [%d]=%d", _j, ints->values[_j].i);
			apt++;
		}
	}

	int dx = ints->nr_vars > 6 ? ints->values[6].i : 0;
	int dy = ints->nr_vars > 7 ? ints->values[7].i : 0;
	int dx2 = ints->nr_vars > 8 ? ints->values[8].i : 0;
	int dy2 = ints->nr_vars > 9 ? ints->values[9].i : 0;
	int dw = ints->nr_vars > 10 ? ints->values[10].i : 0;
	int dh = ints->nr_vars > 11 ? ints->values[11].i : 0;
	int r  = ints->nr_vars > 12 ? ints->values[12].i : 0;
	int g  = ints->nr_vars > 13 ? ints->values[13].i : 0;
	int b  = ints->nr_vars > 14 ? ints->values[14].i : 0;
	int a  = ints->nr_vars > 15 ? ints->values[15].i : 255;
	int interp = ints->nr_vars > 1 ? ints->values[1].i : 0;
	int sx = ints->nr_vars > 2 ? ints->values[2].i : 0;
	int sy = ints->nr_vars > 3 ? ints->values[3].i : 0;
	int sw = ints->nr_vars > 4 ? ints->values[4].i : 0;
	int sh = ints->nr_vars > 5 ? ints->values[5].i : 0;

	/* Get CG name from ArrayString if available */
	struct page *strs = wrap_get_backing_array(ws_slot);
	struct string *cg_name = NULL;
	struct string *text = NULL;
	if (strs) {
		if (strs->nr_vars > 1) {
			int s = strs->values[1].i;
			if (s > 0 && heap_index_valid(s) && heap[s].s)
				cg_name = heap[s].s;
		}
		if (strs->nr_vars > 0) {
			int s = strs->values[0].i;
			if (s > 0 && heap_index_valid(s) && heap[s].s)
				text = heap[s].s;
		}
	}

	switch (cmd) {
	case V14_CP_CREATE:
		if (dw == 0 && dh == 0) {
			dw = dx2 > 0 ? dx2 : 0;
			dh = dy2 > 0 ? dy2 : 0;
		}
		PE_AddCreateToPartsConstructionProcess(parts_no, dw, dh, state);
		break;
	case V14_CP_CREATE_PIXEL_ONLY:
		if (dw == 0 && dh == 0) {
			dw = dx2 > 0 ? dx2 : 0;
			dh = dy2 > 0 ? dy2 : 0;
		}
		PE_AddCreatePixelOnlyToPartsConstructionProcess(parts_no, dw, dh, state);
		break;
	case V14_CP_CREATE_CG:
		if (cg_name)
			PE_AddCreateCGToProcess(parts_no, cg_name, state);
		break;
	case V14_CP_FILL:
		v14_cp_fill_rect(ints, &dx, &dy, &dw, &dh);
		PE_AddFillToPartsConstructionProcess(parts_no, dx, dy, dw, dh, r, g, b, state);
		break;
	case V14_CP_FILL_ALPHA_COLOR:
		v14_cp_fill_rect(ints, &dx, &dy, &dw, &dh);
		PE_AddFillAlphaColorToPartsConstructionProcess(parts_no, dx, dy, dw, dh, r, g, b, a, state);
		break;
	case V14_CP_FILL_AMAP:
		v14_cp_fill_rect(ints, &dx, &dy, &dw, &dh);
		PE_AddFillAMapToPartsConstructionProcess(parts_no, dx, dy, dw, dh, a, state);
		break;
	case V14_CP_FILL_WITH_ALPHA:
		// 0x4fc490 replaces RGBA (only RGB on a surface without alpha).
		// CASConstructionProcess::Fill(r, g, b, a) is this command: a
		// transparent base, as DungeonSelector@BuildAreaParts starts
		// its Area with (255, 128, 0, 0).
		v14_cp_fill_rect(ints, &dx, &dy, &dw, &dh);
		PE_AddFillWithAlphaToPartsConstructionProcess(parts_no, dx, dy, dw, dh, r, g, b, a, state);
		break;
	case V14_CP_DRAW_TEXT:
	case V14_CP_COPY_TEXT:
	case V14_CP_ALPHA_BLEND_TEXT:
	case V14_CP_ONLY_ALPHA_TEXT:
		if (text)
			v14_cp_add_text(parts_no, cmd, ints, wf_slot, dx, dy, text, state);
		break;
	case V14_CP_FILL_GRADATION_HORIZON: {
		/* Gradient fill: use RGBA + RGBA2 for start/end colors, approximate with fill */
		int fw = dw > 0 ? dw : (dx2 > 0 ? dx2 : 16384);
		int fh = dh > 0 ? dh : (dy2 > 0 ? dy2 : 16384);
		PE_AddFillAlphaColorToPartsConstructionProcess(parts_no, dx, dy, fw, fh, r, g, b, a, state);
		break;
	}
	case V14_CP_DRAW_RECT: {
		int fw = dw > 0 ? dw : dx2;
		int fh = dh > 0 ? dh : dy2;
		PE_AddDrawRectToPartsConstructionProcess(parts_no, dx, dy, fw, fh, r, g, b, state);
		break;
	}
	case V14_CP_CUT_CG_BLEND:
	case V14_CP_CUT_CG_SCALE_BLEND:
	case V14_CP_CUT_CG_ALPHA_BLEND:
	case V14_CP_CUT_CG_SCALE_ALPHA_BLEND:
		if (cg_name)
			PE_AddDrawCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, sw, sh, interp, state);
		break;
	case V14_CP_CG_BLEND: {
		struct cg_metrics metrics;
		if (cg_name && asset_cg_get_metrics_by_name(cg_name->text, &metrics))
			PE_AddDrawCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, metrics.w, metrics.h, 0, 0, metrics.w, metrics.h, interp, state);
		break;
	}
	case V14_CP_CUT_CG_COPY:
	case V14_CP_CUT_CG_SCALE_COPY:
	case V14_CP_CUT_CG_ONLY_ALPHA:
	case V14_CP_CUT_CG_SCALE_ONLY_ALPHA:
		if (cg_name)
			PE_AddCopyCutCGToPartsConstructionProcess(parts_no, cg_name,
				dx, dy, dw, dh, sx, sy, sw, sh, interp, state);
		break;
	case V14_CP_HBLUR_FILTER:
	case V14_CP_VBLUR_FILTER:
		PE_AddBlurToPartsConstructionProcess(parts_no, cmd == V14_CP_VBLUR_FILTER,
			dx, dy, dw, dh, V14_CP_INT(30, 0) != 0, V14_CP_INT(31, 0), state);
		break;
	case V14_CP_GRAY_FILTER:
	case V14_CP_ADD_FILTER:
	case V14_CP_MUL_FILTER: {
		/* Filter stubs — no-op, the parts texture is already rendered */
		static int filter_warn = 0;
		if (filter_warn++ < 3)
			WARNING("AddPartsConstructionProcess: filter type %d (stub) parts=%d", cmd, parts_no);
		break;
	}
	case V14_CP_DRAW_LINE:
	case V14_CP_DRAW_LINE_WITH_ALPHA: {
		int x1 = dx, y1 = dy, x2 = dx2, y2 = dy2;
		int lx = x1 < x2 ? x1 : x2;
		int ly = y1 < y2 ? y1 : y2;
		int lw = abs(x2 - x1);
		int lh = abs(y2 - y1);
		if (lw == 0) lw = 1;
		if (lh == 0) lh = 1;
		PE_AddFillAlphaColorToPartsConstructionProcess(parts_no, lx, ly, lw, lh, r, g, b, a, state);
		break;
	}
	case V14_CP_MUL_AMAP_GRADATION_HORIZON:
	case V14_CP_MUL_AMAP_GRADATION_VERTICAL:
		PE_AddMulAMapGradationToPartsConstructionProcess(parts_no,
			cmd == V14_CP_MUL_AMAP_GRADATION_VERTICAL, dx, dy, dw, dh,
			V14_CP_INT(30, 0) != 0, V14_CP_INT(15, 0), V14_CP_INT(19, 0), state);
		break;
	case V14_CP_FILL_CIRCLE_AMAP:
	case V14_CP_FILL_CIRCLE_ALPHA_BLEND:
		PE_AddFillCircleToPartsConstructionProcess(parts_no, cmd == V14_CP_FILL_CIRCLE_ALPHA_BLEND,
			dx, dy, V14_CP_INT(32, 0), r, g, b, V14_CP_INT(15, 0), state);
		break;
	case V14_CP_FILL_CIRCLE_AMAP_IN_RECT:
	case V14_CP_FILL_CIRCLE_ALPHA_BLEND_IN_RECT:
		if (ain->version < 14)
			goto cp_unknown;
		PE_AddFillCircleInRectToPartsConstructionProcess(parts_no,
			cmd == V14_CP_FILL_CIRCLE_ALPHA_BLEND_IN_RECT, dx, dy, dw, dh, r, g, b,
			V14_CP_INT(15, 0), state);
		break;
	case V14_CP_FILL_PIE_IN_RECT:
		if (ain->version < 14)
			goto cp_unknown;
		PE_AddFillPieInRectToPartsConstructionProcess(parts_no, dx, dy, dw, dh,
			V14_CP_INT(38, 0), V14_CP_INT(39, 0), r, g, b, V14_CP_INT(15, 0),
			V14_CP_INT(37, 0), state);
		break;
	case V14_CP_DRAW_CIRCLE_AMAP:
		PE_AddDrawCircleToPartsConstructionProcess(parts_no, dx, dy, V14_CP_INT(32, 0),
			V14_CP_INT(34, 0), V14_CP_INT(15, 0), state);
		break;
	case V14_CP_FILL_POLYGON_ALPHA_BLEND: {
		// 0x506610 fails with fewer than two vertices; the scan draws
		// nothing with fewer than three.
		struct page *pos = wrap_get_backing_array(wp_slot);
		int nr_points = pos ? pos->nr_vars / 2 : 0;
		if (V14_CP_INT(36, 0) || V14_CP_INT(37, 0) || nr_points > PARTS_CP_POLYGON_MAX_POINTS) {
			WARNING("AddPartsConstructionProcess: unsupported polygon (%d points, round %d, angle %d)",
				nr_points, V14_CP_INT(36, 0), V14_CP_INT(37, 0));
			break;
		}
		if (nr_points < 2)
			break;
		int *points = xmalloc(nr_points * 2 * sizeof(int));
		for (int i = 0; i < nr_points * 2; i++)
			points[i] = pos->values[i].i;
		PE_AddFillPolygonToPartsConstructionProcess(parts_no, nr_points, points,
			r, g, b, V14_CP_INT(15, 0), state);
		free(points);
		break;
	}
	case V14_CP_TILE_CG_COPY:
		if (cg_name)
			PE_AddTileCGToPartsConstructionProcess(parts_no, cg_name, dx, dy, dw, dh,
				V14_CP_INT(30, 0) != 0, state);
		break;
	case V14_CP_DRAW_CIRCLE_ALPHA_BLEND_IN_RECT: {
		/* Circle draw — approximate with fill alpha color */
		int fw = dw > 0 ? dw : (dx2 > 0 ? dx2 : 16384);
		int fh = dh > 0 ? dh : (dy2 > 0 ? dy2 : 16384);
		PE_AddFillAlphaColorToPartsConstructionProcess(parts_no, dx, dy, fw, fh, r, g, b, a, state);
		break;
	}
	default:
	cp_unknown: {
		static int cp_warn = 0;
		if (cp_warn++ < 10) {
			WARNING("AddPartsConstructionProcess: unknown type %d parts=%d "
				"ints_nr=%d ints[0..3]=%d,%d,%d,%d",
				cmd, parts_no, ints->nr_vars,
				ints->nr_vars > 0 ? ints->values[0].i : -1,
				ints->nr_vars > 1 ? ints->values[1].i : -1,
				ints->nr_vars > 2 ? ints->values[2].i : -1,
				ints->nr_vars > 3 ? ints->values[3].i : -1);
		}
		break;
	}
	}
#undef V14_CP_INT
}
/* Parts movies: v14 CreatePartsMovie .. GetPartsMovieCurrentTime (HLL
 * 0x59b090 .. 0x59b1c0, movie component 0x575870, player 0x449b30). The movie
 * belongs to the parts state (parts_movie.mc), so PartsEngine.Release -- how
 * the game's CDrawMovie disposes of it -- also stops it. pe_movies lists the
 * states that have one for the per-frame update; an entry whose parts or movie
 * has gone just drops out. */
#define PE_MOVIES_MAX 16
static struct { int parts_no, state; bool used; } pe_movies[PE_MOVIES_MAX];

static struct parts_movie *pe_movie(int parts_no, int state)
{
	if (!parts_state_valid(state))
		return NULL;
	struct parts *p = parts_try_get(parts_no);
	if (!p || p->states[state].type != PARTS_MOVIE || !p->states[state].movie.mc)
		return NULL;
	return &p->states[state].movie;
}

static void pe_movies_add(int parts_no, int state)
{
	int slot = -1;
	for (int i = 0; i < PE_MOVIES_MAX; i++) {
		if (pe_movies[i].used && pe_movies[i].parts_no == parts_no && pe_movies[i].state == state)
			return;
		if (slot < 0 && (!pe_movies[i].used || !pe_movie(pe_movies[i].parts_no, pe_movies[i].state)))
			slot = i;
	}
	if (slot < 0) {
		WARNING("CreatePartsMovie: more than %d movies; parts %d is not drawn", PE_MOVIES_MAX, parts_no);
		return;
	}
	pe_movies[slot].parts_no = parts_no;
	pe_movies[slot].state = state;
	pe_movies[slot].used = true;
}

/* Once per frame (UpdateComponent): every playing parts movie shows the
 * picture due at its audio clock (the original picks it when drawing,
 * 0x44a1b0). */
void PE_update_parts_movies(void)
{
	for (int i = 0; i < PE_MOVIES_MAX; i++) {
		if (!pe_movies[i].used)
			continue;
		struct parts_movie *m = pe_movie(pe_movies[i].parts_no, pe_movies[i].state);
		if (!m) {
			pe_movies[i].used = false;
			continue;
		}
		if (movie_update_texture(m->mc, &m->common.texture))
			parts_dirty(parts_try_get(pe_movies[i].parts_no));
	}
}

/* Red, Green and Blue are the back colour's Y, Cb and Cr (the game's
 * CDrawMovie@SetBackColor converts its RGB): the surface, of the movie's
 * size, shows that colour through the movie shader until the first picture.
 * SoundID and SoundGroup go with the movie's sound (0x449f50 -> 0x4a3140): with
 * the v14 sound groups it plays in that group (movie_set_sound_group); without
 * them they are not used. */
static bool PE_stub_CreatePartsMovie(int number, struct string *filename,
	int soundid, int soundgroup, int red, int green, int blue, int state)
{
	if (!parts_state_valid(--state))
		return false;
	struct movie_context *mc = movie_load(filename->text);
	if (!mc)
		return false;
	struct parts *p = parts_get(number);
	// A movie already there is replaced (the original reopens it only for a
	// different file name; either way it starts again at 0).
	parts_state_reset(&p->states[state], PARTS_MOVIE);
	struct parts_movie *m = &p->states[state].movie;
	m->mc = mc;
	movie_set_sound_group(mc, soundid, soundgroup);
	int w = 0, h = 0;
	movie_get_video_size(mc, &w, &h);
	if (w > 0 && h > 0) {
		uint8_t rgb[3];
		apeg_ycbcr_to_rgb(red, green, blue, rgb);
		gfx_init_texture_rgba(&m->common.texture, w, h, (SDL_Color){ rgb[0], rgb[1], rgb[2], 255 });
		parts_set_dims(p, &m->common, w, h);
	}
	pe_movies_add(number, state);
	parts_dirty(p);
	return true;
}

static bool PE_stub_ReleasePartsMovie(int number, int state)
{
	struct parts_movie *m = pe_movie(number, state - 1);
	if (m) {
		movie_free(m->mc);
		m->mc = NULL;
		m->playing = false;
	}
	return true;
}

/* MSec is where to start (the game passes 0). */
static bool PE_stub_PlayPartsMovie(int number, int msec, int state)
{
	struct parts_movie *m = pe_movie(number, state - 1);
	if (!m)
		return false;
	if (m->playing)
		return true;
	if (msec && !movie_seek(m->mc, msec))
		WARNING("PlayPartsMovie: cannot start at %d ms; playing from the start", msec);
	if (!movie_play(m->mc))
		return false;
	m->playing = true;
	return true;
}

static void PE_stub_SetMovieTime(possibly_unused int number, possibly_unused int msec, possibly_unused int state) { }

/* The end is the end of the sound (0x44aa50). A parts without a movie has
 * ended; so has a missing parts here, where the original says false. */
static bool PE_stub_IsEndPartsMovie(int number, int state)
{
	struct parts_movie *m = pe_movie(number, state - 1);
	return !m || movie_is_end(m->mc);
}

/* The header's total length. */
static int PE_stub_GetPartsMovieEndTime(int number, int state)
{
	struct parts_movie *m = pe_movie(number, state - 1);
	return m ? movie_get_duration(m->mc) : 0;
}

static int PE_stub_GetPartsMovieCurrentTime(int number, int state)
{
	struct parts_movie *m = pe_movie(number, state - 1);
	return m ? movie_get_position(m->mc) : 0;
}

/* ======================================================================
 * v14 batch (fork port): panels, misc component accessors, message
 * window text stubs, back-scene save, child queries, parts movie.
 * Registered from PartsEngine_PostLink via pe_v14_register_batch();
 * static_library_register only fills NULL entries, so none of these
 * can shadow an upstream implementation.
 * ====================================================================== */

/* Component color accessors read the parts' own colours. Motion sets one
 * channel at a time with SetComponentMulColor(n, r, g, b), reading the other
 * two back first; with constant 255/0 stubs every channel but the last was
 * reset, and the warning screen's fade to black (MulColorR/G/B -> 0) turned
 * the white text yellow. Unknown parts read the defaults. */
static int pe_v14_color(int n, bool mul, int channel)
{
	struct parts *parts = parts_try_get(n);
	if (!parts)
		return mul ? 255 : 0;
	SDL_Color c = mul ? parts->local.multiply_color : parts->local.add_color;
	return channel == 0 ? c.r : channel == 1 ? c.g : c.b;
}
static int PE_v14_GetComponentAddColorR(int n) { return pe_v14_color(n, false, 0); }
static int PE_v14_GetComponentAddColorG(int n) { return pe_v14_color(n, false, 1); }
static int PE_v14_GetComponentAddColorB(int n) { return pe_v14_color(n, false, 2); }
static int PE_v14_GetComponentMulColorR(int n) { return pe_v14_color(n, true, 0); }
static int PE_v14_GetComponentMulColorG(int n) { return pe_v14_color(n, true, 1); }
static int PE_v14_GetComponentMulColorB(int n) { return pe_v14_color(n, true, 2); }
/* Native 0x58dc90: changing the rectangle also enables clipping; setting
 * the same rectangle preserves the enable flag. Unknown parts are ignored. */
static void PE_v14_SetComponentEnableClipArea(int n, bool enable)
{
	struct parts *parts = parts_try_get(n);
	if (parts && parts->clip_enabled != enable) {
		parts->clip_enabled = enable;
		parts_dirty(parts);
	}
}
static bool PE_v14_IsComponentEnableClipArea(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts && parts->clip_enabled;
}
static void PE_v14_SetComponentClipArea(int n, int x, int y, int w, int h)
{
	struct parts *parts = parts_try_get(n);
	if (!parts)
		return;
	Rectangle *r = &parts->clip_area;
	if (r->x == x && r->y == y && r->w == w && r->h == h)
		return;
	*r = (Rectangle){ x, y, w, h };
	parts->clip_enabled = true;
	parts_dirty(parts);
}
static int PE_v14_GetComponentClipAreaPosX(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts ? parts->clip_area.x : 0;
}
static int PE_v14_GetComponentClipAreaPosY(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts ? parts->clip_area.y : 0;
}
static int PE_v14_GetComponentClipAreaPosWidth(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts ? parts->clip_area.w : 0;
}
static int PE_v14_GetComponentClipAreaPosHeight(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts ? parts->clip_area.h : 0;
}
/* SetComponentReverseLR/TB: the native setter only stores a flag on an
 * existing parts (0x58e070 writes +0xaa) and ignores an unknown number; the
 * getter returns that parts' own flag, false for an unknown number. AdvStand
 * flips stands placed on the left (AdvStand@PosType::set -> Reverse = Side ==
 * Left) and its Move across sides flips the stand's rect root through a
 * Motion; the flags of a parts and its ancestors combine (parts_set_reverse). */
static void PE_v14_SetComponentReverseLR(int n, bool r)
{
	struct parts *parts = parts_try_get(n);
	if (parts)
		parts_set_reverse(parts, !!r, parts->local.reverse_tb);
}
static void PE_v14_SetComponentReverseTB(int n, bool r)
{
	struct parts *parts = parts_try_get(n);
	if (parts)
		parts_set_reverse(parts, parts->local.reverse_lr, !!r);
}
static bool PE_v14_GetComponentReverseLR(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts && parts->local.reverse_lr;
}
static bool PE_v14_GetComponentReverseTB(int n)
{
	struct parts *parts = parts_try_get(n);
	return parts && parts->local.reverse_tb;
}

static float PE_v14_GetComponentMagX(int n) { return PE_GetPartsMagX(n); }
static float PE_v14_GetComponentMagY(int n) { return PE_GetPartsMagY(n); }

/* Metadata label; no visual effect. */
static void PE_v14_Parts_SetComment(int parts_no, struct string *comment)
{ (void)parts_no; (void)comment; }

/* v14 Parent::get wrapper. Two contract fixes over PE_GetParentPartsNumber:
 * (a) v14 scripts poll Parent::get right after Parent::set, but the
 *     upstream setter only records pending_parent until the next dirty
 *     pass — report the pending value immediately or the script's
 *     Attach loop spins forever (SceneLogo hang, bisect rounds 1-7).
 * (b) "no parent" is 0 in the v14 contract (matches UNIMPL and the
 *     fork), not the upstream -1. */
static int PE_v14_GetParentPartsNumber(int parts_no)
{
	struct parts *parts = parts_try_get(parts_no);
	if (!parts)
		return 0;
	if (parts->pending_parent >= 0)
		return parts->pending_parent;
	if (parts->parent)
		return parts->parent->no;
	return 0;
}

static int PE_v14_NumofChild(int number)
{
	struct parts *p = parts_try_get(number);
	if (!p)
		return 0;
	int count = 0;
	struct parts *child;
	PARTS_FOREACH_CHILD(child, p) {
		count++;
	}
	return count;
}

/* Child queries over the same list NumofChild counts, in insertion order.
 * CParts@GetChild#1 builds the child list as GetChild(i) for i < NumofChild.
 * Returning 0 there (the unimplemented default) made
 * activity::detail::CallUserComponentEventWithChild treat every child as
 * "the activity root" and recurse until the call stack overflowed. */
static int PE_v14_GetChildIndex(int number, int child_no)
{
	struct parts *p = parts_try_get(number);
	if (!p)
		return -1;
	int i = 0;
	struct parts *child;
	PARTS_FOREACH_CHILD(child, p) {
		if (child->no == child_no)
			return i;
		i++;
	}
	return -1;
}

static int PE_v14_GetChild(int number, int index)
{
	struct parts *p = parts_try_get(number);
	if (!p || index < 0)
		return -1;
	int i = 0;
	struct parts *child;
	PARTS_FOREACH_CHILD(child, p) {
		if (i++ == index)
			return child->no;
	}
	return -1;
}

static bool PE_v14_IsExistChild(int number, int child_no)
{
	return PE_v14_GetChildIndex(number, child_no) >= 0;
}

/* The activity loader fills user_component_name from the pactex tree. */
static struct string *PE_v14_GetUserComponentName(int number)
{
	struct parts *p = parts_try_get(number);
	const char *name = p && p->user_component_name ? p->user_component_name : "";
	return make_string(name, strlen(name));
}

static void PE_v14_SetUserComponentName(int number, struct string *name)
{
	struct parts *p = parts_try_get(number);
	if (!p)
		return;
	free(p->user_component_name);
	p->user_component_name = name && name->size ? xstrdup(name->text) : NULL;
}

/* Native 0x53e470 -> 0x5372c0: an existing parts becomes a user component
 * widget (SetComponentType 17, state 1; no change for one) and the data
 * calls act on its key/value map. Without a parts, Get returns "". */
static struct parts *pe_v14_user_component(int number)
{
	struct parts *p = parts_try_get(number);
	if (p && p->component_type != 17)
		PE_SetComponentType(number, 17, 1);
	return p;
}

/* SetUserComponentData (case 695 -> 0x597ff0 -> 0x4e4860). */
static void PE_v14_SetUserComponentData(int number, struct string *key, struct string *value)
{
	struct parts *p = pe_v14_user_component(number);
	if (p)
		parts_uc_data_set(p, key->text, value->text);
}

/* GetUserComponentData (case 696 -> 0x598020): the value for the key, or ""
 * (e.g. SceneHome's Footer: "Button" -> the four footer captions). */
static struct string *PE_v14_GetUserComponentData(int number, struct string *key)
{
	struct parts *p = pe_v14_user_component(number);
	const char *value = p ? parts_uc_data_get(p, key->text) : NULL;
	return value ? make_string(value, strlen(value)) : string_ref(&EMPTY_STRING);
}

/* v14 パネル (component type 14). Every panel function takes the panel
 * widget of its number (0x53e290). The component is looked up as 0x53d920
 * does it (-> 0x53a0b0 -> 0x539c80, 0x578ee0): a number of 0 or less has none
 * (0x539cb0) and the function does nothing; any other number without a
 * component gets one (0x578f0e -> 0x578cb0). A component of another type,
 * a new one included, then becomes a panel with the constructor's values
 * (0x536ff0). The surface is rebuilt in parts/construction.c; a panel that
 * was only made has none here until a size, a colour or a fade is set (the
 * original builds its 200x200 at the next update). */
static struct parts *pe_v14_panel(int number)
{
	if (number <= 0)
		return NULL;
	struct parts *p = parts_get(number);
	// Before the type changes: a parts that is no panel and never had
	// panel values gets the constructor's, not those of the operations
	// it has. One the script gave type 14 first is taken for a loaded
	// panel (see parts_get_panel).
	parts_get_panel(p);
	if (p->component_type != 14)
		PE_SetComponentType(number, 14, 1);
	return p;
}

/* SetPanelSize (case 633 -> 0x5971a0). */
static void PE_v14_SetPanelSize(int parts_no, int w, int h)
{
	struct parts *p = pe_v14_panel(parts_no);
	if (p)
		parts_panel_set_size(p, w, h);
}

/* SetPanelColor (case 634 -> 0x5971f0): the colour replaces the surface,
 * alpha included. */
static void PE_v14_SetPanelColor(int parts_no, int r, int g, int b, int a)
{
	struct parts *p = pe_v14_panel(parts_no);
	if (p)
		parts_panel_set_color(p, r, g, b, a);
}

/* GetPanelR, G, B, A (cases 635..638 -> 0x597260..): the values as they were
 * set, 0 for a number of 0 or less. CPanelParts@ColorA::set reads the other
 * three back to change one. */
static int PE_v14_GetPanelR(int parts_no)
{
	struct parts *p = pe_v14_panel(parts_no);
	return p ? parts_get_panel(p)->r : 0;
}

static int PE_v14_GetPanelG(int parts_no)
{
	struct parts *p = pe_v14_panel(parts_no);
	return p ? parts_get_panel(p)->g : 0;
}

static int PE_v14_GetPanelB(int parts_no)
{
	struct parts *p = pe_v14_panel(parts_no);
	return p ? parts_get_panel(p)->b : 0;
}

static int PE_v14_GetPanelA(int parts_no)
{
	struct parts *p = pe_v14_panel(parts_no);
	return p ? parts_get_panel(p)->a : 0;
}

/* SetPanelAlphaGradationTop, Bottom, Left, Right (cases 639..642 -> 0x5972e0,
 * 0x597340, 0x5973a0, 0x597400) and their getters (643..646 -> 0x597460..):
 * the width of the fade at that edge, 0 for a number of 0 or less. */
static void pe_v14_set_panel_gradation(int parts_no, int side, int size)
{
	struct parts *p = pe_v14_panel(parts_no);
	if (p)
		parts_panel_set_gradation(p, side, size);
}

static int pe_v14_get_panel_gradation(int parts_no, int side)
{
	struct parts *p = pe_v14_panel(parts_no);
	return p ? parts_get_panel(p)->grad[side] : 0;
}

static void PE_v14_SetPanelAlphaGradationTop(int parts_no, int size)
{
	pe_v14_set_panel_gradation(parts_no, 0, size);
}

static void PE_v14_SetPanelAlphaGradationBottom(int parts_no, int size)
{
	pe_v14_set_panel_gradation(parts_no, 1, size);
}

static void PE_v14_SetPanelAlphaGradationLeft(int parts_no, int size)
{
	pe_v14_set_panel_gradation(parts_no, 2, size);
}

static void PE_v14_SetPanelAlphaGradationRight(int parts_no, int size)
{
	pe_v14_set_panel_gradation(parts_no, 3, size);
}

static int PE_v14_GetPanelAlphaGradationTop(int parts_no)
{
	return pe_v14_get_panel_gradation(parts_no, 0);
}

static int PE_v14_GetPanelAlphaGradationBottom(int parts_no)
{
	return pe_v14_get_panel_gradation(parts_no, 1);
}

static int PE_v14_GetPanelAlphaGradationLeft(int parts_no)
{
	return pe_v14_get_panel_gradation(parts_no, 2);
}

static int PE_v14_GetPanelAlphaGradationRight(int parts_no)
{
	return pe_v14_get_panel_gradation(parts_no, 3);
}

/* Flat message-window animations are not implemented. Text and background
 * names are retained by parts/message_window.c for the AIN composer. */
static struct string *PE_v14_GetMessageWindowFlatName(int parts_no)
{
	(void)parts_no;
	return string_ref(&EMPTY_STRING);
}

/* v14 declares: bool SaveBackScene(wrap<array<int>> SaveDataBuffer).
 * The back-scene snapshot is not implemented (backlog display, Wave 6);
 * report success so the script's 画面保管 step doesn't raise system.Error
 * and abort the transition bookkeeping. The fork's void stub returned an
 * undefined (in practice non-zero) value here, so 'true' matches the
 * behaviour the game was verified against. */
static bool PE_v14_SaveBackScene(int buf_slot)
{
	(void)buf_slot;
	return true;
}

/* "Async" CG load: no thread loader, so load synchronously and return
 * true so the ain-side Observer (polling Parts_IsThreadLoading == false)
 * fires its callback immediately. */
static bool PartsEngine_Parts_SetPartsCGThread(int number, struct string *cgname, int state)
{
	PE_SetPartsCG(number, cgname, 0, state);
	return true;
}
#include "pe_v14_gauge.h"
#include "pe_v14_numeral.h"
#include "pe_v14_upper_left.h"
#include "pe_v14_backlog.h"
#include "pe_v14_checkbox.h"
#include "pe_v14_sound_name.h"
#include "pe_v14_stubs.h"

/* Native 0x590770: positive numbers use the get-or-create lookup; only
 * the component's own flag is changed, not its effective eligibility. */
static void PE_v14_SetWheelable(int parts_no, bool enable)
{
	if (ain->version >= 14 && parts_no > 0)
		parts_get(parts_no)->wheelable = enable;
}

static void pe_v14_register_wheel(int libno)
{
	if (ain->version < 14)
		return;
	struct ain_hll_function *fun = get_fun(libno, "Parts_SetWheelable");
	if (!fun || fun->nr_arguments != 2 || !fun->arguments
			|| !pe_v14_numeral_arg_shape(&fun->return_type, 'v')
			|| !pe_v14_numeral_arg_shape(&fun->arguments[0].type, 'i')
			|| !pe_v14_numeral_arg_shape(&fun->arguments[1].type, 'b'))
		return;
	// Before the activity stub; unknown declarations keep their binding.
	static_library_register(&lib_PartsEngine, "Parts_SetWheelable", PE_v14_SetWheelable);
}

/* void UpdateMatrix(bool MessageWindowShow, float MessageWindowMulColorRate,
 * float MessageWindowAlphaRate): native case 13 (0x57bbe9 -> 0x53e780) runs
 * the update of every layer (0x53c490) with both times 0 and without the
 * input, so the show and the two rates reach the parts as in
 * UpdateComponent. The rest of such an update (the parts' own updates at
 * time 0) is not done here. */
static void PE_v14_UpdateMatrix(bool message_window_show, float mul_color_rate, float alpha_rate)
{
	parts_set_message_window_show(message_window_show);
	parts_set_message_window_rates(mul_color_rate, alpha_rate);
}

/* void SetComponentMessageWindowEffectLink(int Number, bool Link) and bool
 * IsComponentMessageWindowEffectLink(int Number): native cases 107 and 108
 * (0x58cb30, 0x58cbc0) write and read +0xae of the component that the
 * get-or-create lookup gives (0x540250 -> 0x56d450 -> 0x53d920 -> 0x53a0b0
 * -> 0x539c80): none for a number of 0 or less (0x539cb0), and then nothing
 * is written and false is read. */
static void PE_v14_SetComponentMessageWindowEffectLink(int number, bool link)
{
	if (number > 0)
		parts_set_message_window_effect_link(parts_get(number), link);
}

static bool PE_v14_IsComponentMessageWindowEffectLink(int number)
{
	return number > 0 && parts_get(number)->message_window_effect_link;
}

// Before the stubs of pe_v14_prelink.h; unknown declarations keep theirs.
static void pe_v14_register_message_window_rates(int libno)
{
	if (ain->version < 14)
		return;
	static const struct {
		const char *name;
		void *fun;
		enum ain_data_type result;
		int nr_arguments;
		enum ain_data_type arguments[3];
	} bindings[] = {
		{ "UpdateMatrix", PE_v14_UpdateMatrix, AIN_VOID, 3, { AIN_BOOL, AIN_FLOAT, AIN_FLOAT } },
		{ "SetComponentMessageWindowEffectLink", PE_v14_SetComponentMessageWindowEffectLink,
		  AIN_VOID, 2, { AIN_INT, AIN_BOOL } },
		{ "IsComponentMessageWindowEffectLink", PE_v14_IsComponentMessageWindowEffectLink,
		  AIN_BOOL, 1, { AIN_INT } },
	};
	for (size_t i = 0; i < sizeof(bindings) / sizeof(bindings[0]); i++) {
		struct ain_hll_function *fun = get_fun(libno, bindings[i].name);
		if (!fun || !fun->arguments || fun->nr_arguments != bindings[i].nr_arguments
				|| !pe_v14_gauge_arg_shape(&fun->return_type, bindings[i].result))
			continue;
		bool match = true;
		for (int j = 0; j < fun->nr_arguments; j++) {
			if (!pe_v14_gauge_arg_shape(&fun->arguments[j].type, bindings[i].arguments[j])) {
				match = false;
				break;
			}
		}
		if (match)
			static_library_register(&lib_PartsEngine, bindings[i].name, bindings[i].fun);
	}
}

/* Fill the v14-only names into the runtime library table. Called from
 * PartsEngine_PostLink, gated on the v14 declaration set; register only
 * fills entries that are still NULL after link_libraries(). */
static void pe_v14_register_batch(int libno)
{
	struct static_library *lib = &lib_PartsEngine;
	static_library_register(lib, "AddPartsConstructionProcess", PartsEngine_AddPartsConstructionProcess);
	static_library_register(lib, "SetPanelSize", PE_v14_SetPanelSize);
	static_library_register(lib, "SetPanelColor", PE_v14_SetPanelColor);
	static_library_register(lib, "GetPanelR", PE_v14_GetPanelR);
	static_library_register(lib, "GetPanelG", PE_v14_GetPanelG);
	static_library_register(lib, "GetPanelB", PE_v14_GetPanelB);
	static_library_register(lib, "GetPanelA", PE_v14_GetPanelA);
	static_library_register(lib, "SetPanelAlphaGradationTop", PE_v14_SetPanelAlphaGradationTop);
	static_library_register(lib, "SetPanelAlphaGradationBottom", PE_v14_SetPanelAlphaGradationBottom);
	static_library_register(lib, "SetPanelAlphaGradationLeft", PE_v14_SetPanelAlphaGradationLeft);
	static_library_register(lib, "SetPanelAlphaGradationRight", PE_v14_SetPanelAlphaGradationRight);
	static_library_register(lib, "GetPanelAlphaGradationTop", PE_v14_GetPanelAlphaGradationTop);
	static_library_register(lib, "GetPanelAlphaGradationBottom", PE_v14_GetPanelAlphaGradationBottom);
	static_library_register(lib, "GetPanelAlphaGradationLeft", PE_v14_GetPanelAlphaGradationLeft);
	static_library_register(lib, "GetPanelAlphaGradationRight", PE_v14_GetPanelAlphaGradationRight);
	static_library_register(lib, "NumofChild", PE_v14_NumofChild);
	static_library_register(lib, "GetChild", PE_v14_GetChild);
	static_library_register(lib, "GetChildIndex", PE_v14_GetChildIndex);
	static_library_register(lib, "IsExistChild", PE_v14_IsExistChild);
	static_library_register(lib, "ClearChild", PE_ClearChild);
	static_library_register(lib, "InsertChild", PE_InsertChild);
	static_library_register(lib, "SaveParts", PE_v14_SaveParts);
	static_library_register(lib, "LoadParts", PE_v14_LoadParts);
	static_library_register(lib, "GetUserComponentName", PE_v14_GetUserComponentName);
	static_library_register(lib, "SetUserComponentName", PE_v14_SetUserComponentName);
	static_library_register(lib, "SetUserComponentData", PE_v14_SetUserComponentData);
	static_library_register(lib, "GetUserComponentData", PE_v14_GetUserComponentData);
	static_library_register(lib, "Parts_SetComment", PE_v14_Parts_SetComment);
	static_library_register(lib, "Parts_GetPartsSize", PE_GetPartsSize);
	static_library_register(lib, "Parts_GetPartsCGDeform", PE_GetPartsCGDeform);
	static_library_register(lib, "Parts_GetParentPartsNumber", PE_v14_GetParentPartsNumber);
	static_library_register(lib, "GetComponentAddColorR", PE_v14_GetComponentAddColorR);
	static_library_register(lib, "GetComponentAddColorG", PE_v14_GetComponentAddColorG);
	static_library_register(lib, "GetComponentAddColorB", PE_v14_GetComponentAddColorB);
	static_library_register(lib, "GetComponentMulColorR", PE_v14_GetComponentMulColorR);
	static_library_register(lib, "GetComponentMulColorG", PE_v14_GetComponentMulColorG);
	static_library_register(lib, "GetComponentMulColorB", PE_v14_GetComponentMulColorB);
	static_library_register(lib, "GetComponentMagX", PE_v14_GetComponentMagX);
	static_library_register(lib, "GetComponentMagY", PE_v14_GetComponentMagY);
	static_library_register(lib, "SetComponentEnableClipArea", PE_v14_SetComponentEnableClipArea);
	static_library_register(lib, "IsComponentEnableClipArea", PE_v14_IsComponentEnableClipArea);
	static_library_register(lib, "SetComponentClipArea", PE_v14_SetComponentClipArea);
	static_library_register(lib, "GetComponentClipAreaPosX", PE_v14_GetComponentClipAreaPosX);
	static_library_register(lib, "GetComponentClipAreaPosY", PE_v14_GetComponentClipAreaPosY);
	static_library_register(lib, "GetComponentClipAreaPosWidth", PE_v14_GetComponentClipAreaPosWidth);
	static_library_register(lib, "GetComponentClipAreaPosHeight", PE_v14_GetComponentClipAreaPosHeight);
	static_library_register(lib, "SetComponentReverseLR", PE_v14_SetComponentReverseLR);
	static_library_register(lib, "SetComponentReverseTB", PE_v14_SetComponentReverseTB);
	static_library_register(lib, "GetComponentReverseLR", PE_v14_GetComponentReverseLR);
	static_library_register(lib, "GetComponentReverseTB", PE_v14_GetComponentReverseTB);
	static_library_register(lib, "GetMessageWindowText", PE_GetMessageWindowText);
	static_library_register(lib, "GetMessageWindowFlatName", PE_v14_GetMessageWindowFlatName);
	static_library_register(lib, "SetMessageWindowTextOriginPosMode", PE_SetMessageWindowTextOriginPosMode);
	static_library_register(lib, "SaveBackScene", PE_v14_SaveBackScene);
	static_library_register(lib, "SetButtonEnable", PE_SetButtonEnable);
	static_library_register(lib, "IsButtonEnable", PE_IsButtonEnable);
	static_library_register(lib, "SetButtonText", PE_SetButtonText);
	static_library_register(lib, "GetButtonText", PE_GetButtonText);
	static_library_register(lib, "SetButtonFontProperty", PE_SetButtonFontProperty);
	static_library_register(lib, "GetButtonFontProperty", PE_GetButtonFontProperty);
	// void SetLayoutBoxPadding(int Number, int Top, int Bottom, int Left,
	// int Right) and int GetLayoutBoxPadding*(int Number): native cases 488
	// to 492 (0x594ec0, 0x594f10..) on +0x50..+0x5c, top, bottom, left, right.
	static_library_register(lib, "SetLayoutBoxPadding", PE_v14_SetLayoutBoxPadding);
	static_library_register(lib, "GetLayoutBoxPaddingTop", PE_get_layoutbox_padding_top);
	static_library_register(lib, "GetLayoutBoxPaddingBottom", PE_get_layoutbox_padding_bottom);
	static_library_register(lib, "GetLayoutBoxPaddingLeft", PE_get_layoutbox_padding_left);
	static_library_register(lib, "GetLayoutBoxPaddingRight", PE_get_layoutbox_padding_right);
	pe_v14_register_gauges(libno);
	pe_v14_register_numerals(libno);
	pe_v14_register_upper_left(libno);
	pe_v14_register_backlog();
	pe_v14_register_checkbox(libno);
	pe_v14_register_message_window_rates(libno);
	pe_v14_register_sound_names(libno);
#include "pe_v14_prelink.h"
}

static void PartsEngine_PreLink(void)
{
	struct ain_hll_function *fun;
	int libno = ain_get_library(ain, "PartsEngine");
	assert(libno >= 0);

	// v14 signature variants (declaration-driven, not version-driven)
	parts_link_cg_name_getter(libno, "GetPartsCGName");
	parts_link_cg_name_getter(libno, "Parts_GetPartsCGName");

	fun = get_fun(libno, "UpdateComponent");
	if (fun && fun->nr_arguments == 5) {
		static_library_replace(&lib_PartsEngine, "UpdateComponent",
				PE_v14_UpdateComponent);
	}

	if (get_fun(libno, "GetMessageUniqueID")) {
		extern void pe_v14_message_replace(void);
		pe_v14_message_replace();
	}

	fun = get_fun(libno, "Save");
	if (fun && fun->nr_arguments >= 1
			&& fun->arguments[0].type.data == AIN_WRAP) {
		static_library_replace(&lib_PartsEngine, "Save", PE_v14_Save);
		static_library_replace(&lib_PartsEngine, "SaveWithoutHideParts",
				PE_v14_SaveWithoutHideParts);
		static_library_replace(&lib_PartsEngine, "Load", PE_v14_Load);
	}

	fun = get_fun(libno, "RemoveController");
	if (fun && fun->nr_arguments >= 1
			&& fun->arguments[0].type.data == AIN_WRAP) {
		static_library_replace(&lib_PartsEngine, "RemoveController",
				PE_v14_RemoveController);
	}

	fun = get_fun(libno, "AddDrawCutCGToPartsConstructionProcess");
	if (fun && fun->nr_arguments == 12) {
		static_library_replace(&lib_PartsEngine, "AddDrawCutCGToPartsConstructionProcess",
				PE_AddDrawCutCGToPartsConstructionProcess);
	}
	fun = get_fun(libno, "AddCopyCutCGToPartsConstructionProcess");
	if (fun && fun->nr_arguments == 12) {
		static_library_replace(&lib_PartsEngine, "AddCopyCutCGToPartsConstructionProcess",
				PE_AddCopyCutCGToPartsConstructionProcess);
	}
	fun = get_fun(libno, "Update");
	if (fun && fun->nr_arguments == 5) {
		static_library_replace(&lib_PartsEngine, "Update",
				PartsEngine_Update_Pascha3PC);
	}
	if (get_fun(libno, "AddController")) {
		PE_enable_multi_controller();
	}
}

// Runs after link_libraries(): static_library_register() requires the
// runtime library table to exist.
static void PartsEngine_PostLink(void)
{
	int libno = ain_get_library(ain, "PartsEngine");
	if (libno < 0)
		return;
	pe_v14_register_wheel(libno);
	// v14 Activity system + pactex loader (declaration-driven)
	if (get_fun(libno, "CreateActivity")) {
		extern void pe_v14_activity_prelink(void);
		pe_v14_activity_prelink();
	}

	// v14 new functions (not in the upstream export table)
	if (get_fun(libno, "GetMessageUniqueID")) {
		extern void pe_v14_message_register(void);
		pe_v14_message_register();
		pe_v14_register_batch(libno);
	}
}
