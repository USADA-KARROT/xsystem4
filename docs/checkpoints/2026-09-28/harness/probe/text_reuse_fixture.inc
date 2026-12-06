/* text-reuse: a text state set again to the text it shows (PE_SetText,
 * which the HLLs' SetText and Parts_SetText are). Some screens of v14 games
 * set the same texts every frame, and laying a text out makes a new texture
 * for each of its characters. Fixed, a text state that PE_SetText laid out
 * from the same text, with the same style and the same global text settings,
 * is not laid out again: its lines and character textures stay, and what
 * PE_SetText does besides (the cursor, the size, the hit box, telling a
 * layout box above) is still done. Anything else is laid out again, and then
 * the result is what a fresh layout makes.
 *
 * "Not laid out again" is seen without timing: a marker colour put into the
 * first character's texture after the first call is still there after the
 * second (a text laid out again has new textures, without it), the lines and
 * the texture names are the same, and the XSYS4_STAGE2_PERF window line
 * counts the calls (set_text=) and those that kept the text
 * (set_text_kept=). "What a fresh layout makes" is the same text set once on
 * a parts that had none, with the same settings: the lines, characters,
 * advances, offsets, texture sizes and every texture's pixels, the size, the
 * origin offset and the hit box are compared.
 *
 *   TR1  The same text twice is kept: on the GBK rule's glyph grid and off
 *        the grid (the SJIS rule).
 *   TR2  Text added in between (AddPartsText): set to the whole text or to
 *        the first part, it is laid out again, as a fresh layout; set again
 *        after that, it is kept.
 *   TR3  The style changed in between, through each setter and SetFont, or
 *        written into the state directly (each field):
 *        laid out again, as a fresh layout with that style. A line space
 *        written directly is no reason to lay out (the lines do not depend on
 *        it): kept, and the size is the fresh layout's.
 *   TR4  Two states of one parts are kept or laid out each on its own.
 *   TR5  A, B, A: the third call lays out again.
 *   TR6  The empty text is kept; empty to a text and a text to empty are
 *        laid out.
 *   TR7  A parts released and made again with the same number: laid out.
 *   TR8  A global text setting changed in between (the character rule, the
 *        text x scale, the edge advance, a font, the engine version): laid
 *        out again, as a fresh layout with the new setting.
 *   TR9  XSYS4_NO_TEXT_REUSE=1: every call lays out again, and a warning
 *        says so once. TR9Z and TR9E: "0" and "" are the default (kept).
 *   TR10 Kept, the rest of PE_SetText is still done: a vertical layout box
 *        above a text off the grid is told again, and the origin offset and
 *        hit box follow an origin mode written into the parts directly, as
 *        when the text is laid out.
 *   TR11 A loaded text (PE_Save, PE_Load) is laid out again.
 *   TR12 The same length, other bytes (off the grid and on it): laid out, as
 *        a fresh layout.
 *   TR13 No copy of a set text is left after a release, a state type change
 *        and a load (the probe's allocation tracking).
 *   TR14 One colour channel changed (color r, b, a; edge colour g, b, a):
 *        laid out, as a fresh layout.
 *   TR15 ain_is_gb18030 alone, then the character rule alone: laid out, as
 *        a fresh layout.
 *   TR16 The second font (font_ttf[1]) changed under a face 1 text: laid
 *        out, as a fresh layout.
 *   TR17 The .fnl path changed where the grid does not change with it (the
 *        SJIS rule, and the GBK rule with a path before and after): laid out.
 *   TR18 Kept on the grid with a character spacing: the size, origin offset
 *        and hit box are a fresh layout's.
 *   TR19 The text x scale changed within one integer (1 to 1.25): laid out,
 *        as a fresh layout.
 *   TR20 Kept on the grid after the text surface area, the origin mode and
 *        the line space changed: the size, origin offset and hit box are
 *        those of the text laid out again.
 *   TR21 A text state made a gauge and a text again: the same text is laid
 *        out, as a fresh layout; set again, it is kept.
 *
 * Every case forks, sets the character rule itself (so the mode checks the
 * same with and without XS4_PROBE_GBK), turns the XSYS4_STAGE2_PERF counts
 * on, and has the construction fixture's GL context with the repo's fonts.
 * Requires forked_cases.inc, gbk_chars_fixture.inc,
 * construction_fixture.inc and text_size_fixture.inc (ts_real_fonts).
 */

#define TR_JIA "\xbc\xd7"	/* GBK: lead byte outside the SJIS lead range */
#define TR_CE "\x9c\x79"	/* GBK: lead byte inside it */
#define TR_GBK TR_JIA "A" TR_CE "b"
#define TR_SJIS "Ab" "\x82\xa0" "g"

extern struct font *font_ttf[2];

static struct parts_text *tr_text(int no, int state)
{
	struct parts *p = parts_try_get(no);
	return p && p->states[state - 1].type == PARTS_TEXT ? &p->states[state - 1].text : NULL;
}

static void tr_set(int no, int state, const char *text, const char *what)
{
	struct string *s = cstr_to_string(text);
	XC_CHECK(PE_SetText(no, s, state), "%s: SetText(%d, state %d) failed", what, no, state);
	free_string(s);
}

static void tr_add(int no, int state, const char *text, const char *what)
{
	struct string *s = cstr_to_string(text);
	XC_CHECK(PE_AddPartsText(no, s, state), "%s: AddPartsText(%d, state %d) failed", what, no, state);
	free_string(s);
}

/* The first character with a texture, or NULL. */
static struct parts_text_char *tr_first_char(struct parts_text *t)
{
	for (unsigned i = 0; t && i < t->nr_lines; i++)
		for (int c = 0; c < t->lines[i].nr_chars; c++)
			if (t->lines[i].chars[c].t.handle && t->lines[i].chars[c].t.w > 0 && t->lines[i].chars[c].t.h > 0)
				return &t->lines[i].chars[c];
	return NULL;
}

/* A marker colour (1, 2, 3) at (0, 0) of the first character's texture (gfx_fill keeps the
 * alpha that is there; a texture a layout makes holds no such colour). */
static bool tr_mark(int no, int state, const char *what)
{
	struct parts_text_char *ch = tr_first_char(tr_text(no, state));
	XC_CHECK(ch != NULL, "%s: no character texture to mark", what);
	if (!ch)
		return false;
	gfx_fill(&ch->t, 0, 0, 1, 1, 1, 2, 3);
	SDL_Color c = gfx_get_pixel(&ch->t, 0, 0);
	if (c.r != 1 || c.g != 2 || c.b != 3)
		xc_env_fail("a marker pixel cannot be written into a character texture");
	return true;
}

static bool tr_marked(int no, int state)
{
	struct parts_text_char *ch = tr_first_char(tr_text(no, state));
	if (!ch)
		return false;
	SDL_Color c = gfx_get_pixel(&ch->t, 0, 0);
	return c.r == 1 && c.g == 2 && c.b == 3;
}

/* What identifies the layout: the lines array and every texture name. */
struct tr_id {
	const void *lines;
	unsigned n;
	GLuint names[64];
};

static void tr_identity(int no, int state, struct tr_id *id)
{
	memset(id, 0, sizeof *id);
	struct parts_text *t = tr_text(no, state);
	if (!t)
		return;
	id->lines = t->lines;
	for (unsigned i = 0; i < t->nr_lines; i++)
		for (int c = 0; c < t->lines[i].nr_chars && id->n < 64; c++)
			id->names[id->n++] = t->lines[i].chars[c].t.handle;
}

static bool tr_same_identity(const struct tr_id *a, const struct tr_id *b)
{
	return a->lines == b->lines && a->n == b->n && !memcmp(a->names, b->names, a->n * sizeof a->names[0]);
}

static uint64_t tr_fnv(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * 0x100000001b3ull;
	return h;
}

#define TR_FNV(h, v) tr_fnv(h, &(v), sizeof(v))

/* Everything a layout makes, as one number, and a few of its values. */
static uint64_t tr_digest(int no, int state, char *desc, size_t n)
{
	uint64_t h = 0xcbf29ce484222325ull;
	struct parts *p = parts_try_get(no);
	struct parts_text *t = tr_text(no, state);
	if (!p || !t) {
		snprintf(desc, n, "no text state");
		return 0;
	}
	int chars = 0;
	h = TR_FNV(h, t->nr_lines);
	for (unsigned i = 0; i < t->nr_lines; i++) {
		struct parts_text_line *l = &t->lines[i];
		h = TR_FNV(h, l->nr_chars);
		h = TR_FNV(h, l->height);
		h = TR_FNV(h, l->width);
		for (int c = 0; c < l->nr_chars; c++) {
			struct parts_text_char *ch = &l->chars[c];
			h = tr_fnv(h, ch->ch, sizeof ch->ch);
			h = TR_FNV(h, ch->advance);
			h = TR_FNV(h, ch->off);
			h = TR_FNV(h, ch->t.w);
			h = TR_FNV(h, ch->t.h);
			if (ch->t.handle && ch->t.w > 0 && ch->t.h > 0) {
				uint8_t *px = gfx_get_pixels(&ch->t);
				h = tr_fnv(h, px, (size_t)ch->t.w * ch->t.h * 4);
				free(px);
			}
			chars++;
		}
	}
	h = TR_FNV(h, t->common.w);
	h = TR_FNV(h, t->common.h);
	h = TR_FNV(h, t->common.origin_offset);
	h = TR_FNV(h, t->common.hitbox);
	h = TR_FNV(h, t->cursor.x);
	h = TR_FNV(h, t->cursor.y);
	snprintf(desc, n, "%u line(s), %d character(s), %dx%d, origin (%d,%d)", t->nr_lines, chars, t->common.w,
		 t->common.h, t->common.origin_offset.x, t->common.origin_offset.y);
	return h;
}

/* The layout of (no, state) is a fresh layout's: (ref, state) set once. */
static void tr_expect_fresh(int no, int ref, int state, const char *what)
{
	char a[160], b[160];
	uint64_t x = tr_digest(no, state, a, sizeof a), y = tr_digest(ref, state, b, sizeof b);
	XC_CHECK(x && x == y, "%s: not what a fresh layout makes (%s; fresh: %s)", what, a, b);
}

/* Set again to the same text after a marker: kept (marker and names stay). */
static void tr_expect_kept(int no, int state, const char *text, const char *what)
{
	struct tr_id before, after;
	if (!tr_mark(no, state, what))
		return;
	tr_identity(no, state, &before);
	tr_set(no, state, text, what);
	tr_identity(no, state, &after);
	XC_CHECK(tr_marked(no, state), "%s: laid out again (the marker is gone)", what);
	XC_CHECK(tr_same_identity(&before, &after), "%s: new lines or textures", what);
}

/* Set after a marker: laid out again (the marker is gone). */
static void tr_expect_laid(int no, int state, const char *text, const char *what)
{
	tr_mark(no, state, what);
	tr_set(no, state, text, what);
	XC_CHECK(!tr_marked(no, state), "%s: not laid out again (the marker is still there)", what);
}

/* stdout and stderr captured around one call of the window end. */
static bool tr_perf_counts(unsigned *calls, unsigned *kept)
{
	fflush(NULL);
	FILE *f = tmpfile();
	if (!f)
		xc_env_fail("cannot make a capture file");
	int o = dup(1), e = dup(2);
	dup2(fileno(f), 1);
	dup2(fileno(f), 2);
	perf_trace_window_end(false, false);
	fflush(NULL);
	dup2(o, 1);
	dup2(e, 2);
	close(o);
	close(e);
	char buf[4096] = "";
	rewind(f);
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	buf[n] = 0;
	fclose(f);
	const char *split = strstr(buf, "STAGE2_SPLIT t_ms=");
	const char *p = split ? strstr(split, " set_text=") : NULL;
	return p && sscanf(p, " set_text=%u set_text_kept=%u", calls, kept) == 2;
}

/* The counts since the last call (or the case's start). */
static void tr_expect_counts(unsigned want_calls, unsigned want_kept, const char *what)
{
	unsigned calls = 0, kept = 0;
	bool found = tr_perf_counts(&calls, &kept);
	XC_CHECK(found, "%s: no set_text= and set_text_kept= at the end of the STAGE2_SPLIT line", what);
	if (found)
		XC_CHECK(calls == want_calls && kept == want_kept, "%s: set_text=%u set_text_kept=%u, want %u and %u",
			 what, calls, kept, want_calls, want_kept);
}

/* The character rule, the GL context with the repo's fonts, the counts on. */
static void tr_setup(bool gbk)
{
	if (gbk)
		gk_enable();
	else
		gk_force_sjis();
	cn_gl_setup();
	ts_real_fonts();
	if (setenv("XSYS4_STAGE2_PERF", "1", 1))
		xc_env_fail("cannot set XSYS4_STAGE2_PERF");
	perf_trace_init();
	if (!perf_trace_on())
		xc_env_fail("XSYS4_STAGE2_PERF did not turn the counts on");
	xc_ready();
}

/* --- TR1 --- */
static void tr1_same(void)
{
	tr_setup(true);
	tr_set(9101, 1, TR_GBK, "TR1 grid");
	tr_expect_kept(9101, 1, TR_GBK, "TR1 grid");
	tr_set(9102, 1, TR_GBK, "TR1 grid, fresh");
	tr_expect_counts(3, 1, "TR1 grid");
	char a[160], b[160];
	tr_digest(9101, 1, a, sizeof a);
	tr_digest(9102, 1, b, sizeof b);
	XC_CHECK(!strcmp(a, b), "TR1 grid: kept as %s, a fresh layout is %s", a, b);
	gk_force_sjis();
	tr_set(9103, 1, TR_SJIS, "TR1 off the grid");
	tr_expect_kept(9103, 1, TR_SJIS, "TR1 off the grid");
	tr_expect_kept(9103, 1, TR_SJIS, "TR1 off the grid, third call");
	tr_expect_counts(3, 2, "TR1 off the grid");
	printf("  TR1: kept on the grid and off it (%s)\n", a);
}

/* --- TR2 --- */
static void tr2_added(void)
{
	tr_setup(true);
	tr_set(9201, 1, "AB", "TR2");
	tr_add(9201, 1, TR_JIA "c", "TR2");
	tr_expect_laid(9201, 1, "AB" TR_JIA "c", "TR2 the whole text");
	tr_set(9202, 1, "AB" TR_JIA "c", "TR2 fresh");
	tr_expect_fresh(9201, 9202, 1, "TR2 the whole text");
	tr_expect_kept(9201, 1, "AB" TR_JIA "c", "TR2 set again");
	tr_set(9203, 1, "AB", "TR2");
	tr_add(9203, 1, "\nCD", "TR2");
	tr_expect_laid(9203, 1, "AB", "TR2 the first part");
	tr_set(9204, 1, "AB", "TR2 fresh");
	tr_expect_fresh(9203, 9204, 1, "TR2 the first part");
	tr_expect_counts(7, 1, "TR2");
}

/* --- TR3 --- */
static void tr3_setter(int i, int no)
{
	switch (i) {
	case 0: PE_SetPartsFontType(no, 1, 1); break;
	case 1: PE_SetPartsFontSize(no, 24, 1); break;
	case 2: PE_SetPartsFontColor(no, 200, 100, 50, 1); break;
	case 3: PE_SetPartsFontBoldWeight(no, 1.0f, 1); break;
	case 4: PE_SetPartsFontEdgeColor(no, 10, 20, 30, 1); break;
	case 5: PE_SetPartsFontEdgeWeight(no, 2.0f, 1); break;
	case 6: PE_SetTextCharSpace(no, 3, 1); break;
	case 7: PE_SetTextLineSpace(no, 5, 1); break;
	case 8: PE_SetFont(no, 0, 16, 255, 255, 255, 0.0f, 0, 0, 0, 0.0f, 1); break;
	}
}

static const char *const tr3_setter_names[] = { "SetPartsFontType", "SetPartsFontSize", "SetPartsFontColor",
	"SetPartsFontBoldWeight", "SetPartsFontEdgeColor", "SetPartsFontEdgeWeight", "SetTextCharSpace",
	"SetTextLineSpace", "SetFont" };

static void tr3_field(int i, struct text_style *ts)
{
	switch (i) {
	case 0: ts->face = 1; break;
	case 1: ts->size = 22.0f; break;
	case 2: ts->bold_width = 1.0f; break;
	case 3: ts->weight = FW_BOLD; break;
	case 4: ts->bold_weight = 1.0f; break;
	case 5: ts->edge_left = 1.0f; break;
	case 6: ts->edge_up = 1.0f; break;
	case 7: ts->edge_right = 1.0f; break;
	case 8: ts->edge_down = 1.0f; break;
	case 9: ts->color.g = 10; break;
	case 10: ts->edge_color.r = 200; break;
	case 11: ts->scale_x = 0.5f; break;
	case 12: ts->space_scale_x = 0.5f; break;
	case 13: ts->font_spacing = 2.0f; break;
	case 14: ts->font_size = NULL; break;
	}
}

static const char *const tr3_field_names[] = { "face", "size", "bold_width", "weight", "bold_weight", "edge_left",
	"edge_up", "edge_right", "edge_down", "color", "edge_color", "scale_x", "space_scale_x", "font_spacing",
	"font_size" };

static void tr3_style(void)
{
	tr_setup(true);
	const char *text = TR_GBK " \n" TR_CE "d";
	unsigned calls = 0;
	char what[96];
	for (int i = 0; i < 9; i++) {
		int no = 9300 + i, ref = 9320 + i;
		snprintf(what, sizeof what, "TR3 %s", tr3_setter_names[i]);
		tr_set(no, 1, text, what);
		tr3_setter(i, no);
		tr_expect_laid(no, 1, text, what);
		tr3_setter(i, ref);
		tr_set(ref, 1, text, what);
		tr_expect_fresh(no, ref, 1, what);
		calls += 3;
	}
	for (int i = 0; i < 15; i++) {
		int no = 9340 + i, ref = 9360 + i;
		snprintf(what, sizeof what, "TR3 %s written directly", tr3_field_names[i]);
		tr_set(no, 1, text, what);
		struct parts_text *t = tr_text(no, 1);
		if (i == 14)
			XC_CHECK(t && t->ts.font_size, "%s: the layout left no font size to clear", what);
		if (t)
			tr3_field(i, &t->ts);
		tr_expect_laid(no, 1, text, what);
		struct parts_text *r = parts_get_text(parts_get(ref), 0);
		tr3_field(i, &r->ts);
		tr_set(ref, 1, text, what);
		tr_expect_fresh(no, ref, 1, what);
		calls += 3;
	}
	tr_expect_counts(calls, 0, "TR3");
	/* The line space: kept, the size follows it. */
	tr_set(9390, 1, text, "TR3 line space");
	struct parts_text *t = tr_text(9390, 1);
	if (t)
		t->line_space = 7;
	tr_expect_kept(9390, 1, text, "TR3 line space written directly");
	parts_get_text(parts_get(9391), 0)->line_space = 7;
	tr_set(9391, 1, text, "TR3 line space, fresh");
	XC_CHECK(PE_GetPartsWidth(9390, 1) == PE_GetPartsWidth(9391, 1) &&
		 PE_GetPartsHeight(9390, 1) == PE_GetPartsHeight(9391, 1),
		 "TR3 line space: kept at %dx%d, a fresh layout is %dx%d", PE_GetPartsWidth(9390, 1),
		 PE_GetPartsHeight(9390, 1), PE_GetPartsWidth(9391, 1), PE_GetPartsHeight(9391, 1));
	tr_expect_counts(3, 1, "TR3 line space");
	printf("  TR3: 9 setters and 15 fields laid out again; the line space kept at %dx%d\n",
	       PE_GetPartsWidth(9390, 1), PE_GetPartsHeight(9390, 1));
}

/* --- TR4 --- */
static void tr4_states(void)
{
	tr_setup(true);
	tr_set(9401, 1, TR_GBK, "TR4 state 1");
	tr_set(9401, 2, "XY" TR_CE, "TR4 state 2");
	tr_mark(9401, 1, "TR4 state 1");
	tr_expect_kept(9401, 2, "XY" TR_CE, "TR4 state 2 again");
	XC_CHECK(tr_marked(9401, 1), "TR4: state 1 laid out again when state 2 was set");
	tr_expect_kept(9401, 1, TR_GBK, "TR4 state 1 again");
	tr_mark(9401, 2, "TR4 state 2");
	tr_expect_laid(9401, 1, "Q", "TR4 state 1 to another text");
	XC_CHECK(tr_marked(9401, 2), "TR4: state 2 laid out again when state 1 was");
	tr_expect_kept(9401, 2, "XY" TR_CE, "TR4 state 2 after state 1 changed");
	tr_expect_counts(6, 3, "TR4");
}

/* --- TR5 --- */
static void tr5_aba(void)
{
	tr_setup(true);
	tr_set(9501, 1, TR_GBK, "TR5 A");
	tr_expect_laid(9501, 1, "B" TR_CE, "TR5 B");
	tr_expect_laid(9501, 1, TR_GBK, "TR5 A again");
	tr_set(9502, 1, TR_GBK, "TR5 fresh");
	tr_expect_fresh(9501, 9502, 1, "TR5 A again");
	tr_expect_counts(4, 0, "TR5");
}

/* --- TR6 --- */
static void tr6_empty(void)
{
	tr_setup(true);
	struct tr_id a, b;
	tr_set(9601, 1, "", "TR6 empty");
	tr_identity(9601, 1, &a);
	tr_set(9601, 1, "", "TR6 empty again");
	tr_identity(9601, 1, &b);
	XC_CHECK(tr_same_identity(&a, &b), "TR6 empty again: new lines");
	tr_set(9602, 1, "", "TR6 fresh");
	tr_expect_fresh(9601, 9602, 1, "TR6 empty again");
	tr_expect_counts(3, 1, "TR6 empty");
	tr_set(9601, 1, TR_GBK, "TR6 empty to a text");
	tr_set(9603, 1, TR_GBK, "TR6 fresh");
	tr_expect_fresh(9601, 9603, 1, "TR6 empty to a text");
	tr_mark(9601, 1, "TR6 a text");
	tr_set(9601, 1, "", "TR6 a text to empty");
	tr_expect_fresh(9601, 9602, 1, "TR6 a text to empty");
	tr_expect_counts(3, 0, "TR6 changes");
	gk_force_sjis();
	tr_set(9604, 1, "", "TR6 empty off the grid");
	tr_identity(9604, 1, &a);
	tr_set(9604, 1, "", "TR6 empty off the grid again");
	tr_identity(9604, 1, &b);
	XC_CHECK(tr_same_identity(&a, &b), "TR6 empty off the grid again: new lines");
	tr_expect_counts(2, 1, "TR6 off the grid");
}

/* --- TR7 --- */
static void tr7_release(void)
{
	tr_setup(true);
	tr_set(9701, 1, TR_GBK, "TR7");
	PE_ReleaseParts(9701);
	XC_CHECK(!parts_try_get(9701), "TR7: the parts is still there after PE_ReleaseParts");
	tr_set(9701, 1, TR_GBK, "TR7 made again");
	tr_set(9702, 1, TR_GBK, "TR7 fresh");
	tr_expect_fresh(9701, 9702, 1, "TR7 made again");
	tr_expect_counts(3, 0, "TR7");
}

/* --- TR8 --- */
static void tr8_change(int i, bool set)
{
	static struct font *saved;
	static float scale;
	static int version;
	switch (i) {
	case 0: if (set) gk_force_sjis(); else gk_enable(); break;
	case 1: if (set) { scale = config.text_x_scale; config.text_x_scale = 0.5f; } else config.text_x_scale = scale; break;
	case 2: gfx_text_advance_edges = set; break;
	case 3: if (set) { saved = font_ttf[0]; font_ttf[0] = font_ttf[1]; } else font_ttf[0] = saved; break;
	case 4: if (set) { version = ain->version; ain->version = 13; } else ain->version = version; break;
	}
}

static const char *const tr8_names[] = { "the character rule", "the text x scale", "the edge advance",
	"the font", "the engine version" };

static void tr8_global(void)
{
	tr_setup(true);
	char what[96];
	for (int i = 0; i < 5; i++) {
		int no = 9800 + i, ref = 9820 + i;
		snprintf(what, sizeof what, "TR8 %s", tr8_names[i]);
		/* An edge, so that the edge advance matters off the grid; given
		 * before the text, so that only the setting changes after it. */
		PE_SetPartsFontEdgeWeight(no, 1.0f, 1);
		tr_set(no, 1, TR_GBK "hy", what);
		tr8_change(i, true);
		tr_expect_laid(no, 1, TR_GBK "hy", what);
		PE_SetPartsFontEdgeWeight(ref, 1.0f, 1);
		tr_set(ref, 1, TR_GBK "hy", what);
		tr_expect_fresh(no, ref, 1, what);
		tr8_change(i, false);
		/* Back to the setting the text was first laid out with: laid out
		 * again (it was laid out with the other one). */
		snprintf(what, sizeof what, "TR8 %s set back", tr8_names[i]);
		tr_expect_laid(no, 1, TR_GBK "hy", what);
	}
	tr_expect_counts(20, 0, "TR8");
}

/* --- TR9 --- */
static void tr9_off_value(const char *value, bool kept, const char *what)
{
	if (setenv("XSYS4_NO_TEXT_REUSE", value, 1))
		xc_env_fail("cannot set XSYS4_NO_TEXT_REUSE");
	tr_setup(true);
	fflush(NULL);
	FILE *f = tmpfile();
	if (!f)
		xc_env_fail("cannot make a capture file");
	int o = dup(1), e = dup(2);
	dup2(fileno(f), 1);
	dup2(fileno(f), 2);
	tr_set(9901, 1, TR_GBK, what);
	tr_set(9901, 1, TR_GBK, what);
	tr_set(9901, 1, TR_GBK, what);
	fflush(NULL);
	dup2(o, 1);
	dup2(e, 2);
	close(o);
	close(e);
	char buf[4096] = "";
	rewind(f);
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	buf[n] = 0;
	fclose(f);
	int warned = 0;
	for (const char *p = buf; (p = strstr(p, "XSYS4_NO_TEXT_REUSE")); p++)
		warned++;
	XC_CHECK(warned == (kept ? 0 : 1), "%s: %d warning(s) naming XSYS4_NO_TEXT_REUSE, want %d", what, warned,
		 kept ? 0 : 1);
	/* Compared with a fresh layout before the marker goes in. */
	tr_set(9902, 1, TR_GBK, what);
	tr_expect_fresh(9901, 9902, 1, what);
	if (kept)
		tr_expect_kept(9901, 1, TR_GBK, what);
	else
		tr_expect_laid(9901, 1, TR_GBK, what);
	tr_expect_counts(5, kept ? 3 : 0, what);
	unsetenv("XSYS4_NO_TEXT_REUSE");
}

static void tr9_off(void) { tr9_off_value("1", false, "TR9 XSYS4_NO_TEXT_REUSE=1"); }
static void tr9_zero(void) { tr9_off_value("0", true, "TR9Z XSYS4_NO_TEXT_REUSE=0"); }
static void tr9_empty(void) { tr9_off_value("", true, "TR9E XSYS4_NO_TEXT_REUSE empty"); }

/* --- TR10 --- */
static void tr10_rest(void)
{
	tr_setup(false);
	/* A vertical layout box (the default of a layout box state) above. */
	struct parts *box = parts_get(9951);
	parts_get_layout_box(box);
	PE_SetParentPartsNumber(9952, 9951);
	tr_set(9952, 1, TR_SJIS, "TR10 in a box");
	PE_UpdateComponent(0);
	XC_CHECK(!box->dirty, "TR10: the box is still to be laid out after PE_UpdateComponent");
	tr_expect_kept(9952, 1, TR_SJIS, "TR10 in a box");
	XC_CHECK(box->dirty, "TR10: kept, the layout box above was not told");
	/* The origin mode written directly: the size is set again, as a
	 * layout sets it, which takes the mode. */
	tr_set(9953, 1, TR_SJIS, "TR10 origin");
	tr_set(9954, 1, TR_SJIS, "TR10 origin, laid out");
	parts_get(9953)->origin_mode = 5;
	parts_get(9954)->origin_mode = 5;
	tr_expect_kept(9953, 1, TR_SJIS, "TR10 origin");
	tr_set(9954, 1, "x", "TR10 origin, laid out");
	tr_set(9954, 1, TR_SJIS, "TR10 origin, laid out");
	struct parts_text *k = tr_text(9953, 1), *l = tr_text(9954, 1);
	XC_CHECK(k && l && k->common.w > 0 && !memcmp(&k->common.origin_offset, &l->common.origin_offset, sizeof(Point))
		 && !memcmp(&k->common.hitbox, &l->common.hitbox, sizeof(Rectangle)),
		 "TR10 origin: kept, the origin offset is (%d,%d) and the hit box at (%d,%d); laid out, (%d,%d) and (%d,%d)",
		 k ? k->common.origin_offset.x : 0, k ? k->common.origin_offset.y : 0, k ? k->common.hitbox.x : 0,
		 k ? k->common.hitbox.y : 0, l ? l->common.origin_offset.x : 0, l ? l->common.origin_offset.y : 0,
		 l ? l->common.hitbox.x : 0, l ? l->common.hitbox.y : 0);
	XC_CHECK(k && k->common.origin_offset.x == -(k->common.w / 2) && k->common.origin_offset.y == -(k->common.h / 2),
		 "TR10 origin: kept, the origin offset (%d,%d) is not the middle of %dx%d", k ? k->common.origin_offset.x : 0,
		 k ? k->common.origin_offset.y : 0, k ? k->common.w : 0, k ? k->common.h : 0);
	tr_expect_counts(7, 2, "TR10");
}

/* --- TR11 --- */
static void tr11_loaded(void)
{
	tr_setup(true);
	tr_set(9981, 1, TR_GBK, "TR11");
	struct page *saved = NULL;
	XC_CHECK(PE_Save(&saved) && saved, "TR11: PE_Save failed");
	if (!saved)
		return;
	XC_CHECK(PE_Load(&saved), "TR11: PE_Load failed");
	tr_expect_laid(9981, 1, TR_GBK, "TR11 after loading");
	tr_set(9982, 1, TR_GBK, "TR11 fresh");
	tr_expect_fresh(9981, 9982, 1, "TR11 after loading");
	tr_expect_kept(9981, 1, TR_GBK, "TR11 set again");
	tr_expect_counts(4, 1, "TR11");
	delete_page_vars(saved);
	free_page(saved);
}

/* The size, origin offset and hit box of a text state, as text. */
static void tr_box(int no, int state, char *out, size_t n)
{
	struct parts_text *t = tr_text(no, state);
	if (!t) {
		snprintf(out, n, "no text state");
		return;
	}
	snprintf(out, n, "%u line(s), %dx%d, origin (%d,%d), hit box (%d,%d %dx%d)", t->nr_lines, t->common.w,
		 t->common.h, t->common.origin_offset.x, t->common.origin_offset.y, t->common.hitbox.x,
		 t->common.hitbox.y, t->common.hitbox.w, t->common.hitbox.h);
}

static void tr_expect_same_box(int no, int ref, int state, const char *what)
{
	char a[200], b[200];
	tr_box(no, state, a, sizeof a);
	tr_box(ref, state, b, sizeof b);
	XC_CHECK(tr_text(no, state) && !strcmp(a, b), "%s: kept as %s, laid out as %s", what, a, b);
}

/* --- TR12 --- */
/* Guards: the keep test compares the length only, not the bytes. */
static void tr12_same_length(void)
{
	tr_setup(false);
	tr_set(10001, 1, "AB", "TR12 off the grid");
	tr_expect_laid(10001, 1, "AC", "TR12 off the grid, same length");
	tr_set(10002, 1, "AC", "TR12 off the grid, fresh");
	tr_expect_fresh(10001, 10002, 1, "TR12 off the grid");
	gk_enable();
	XC_CHECK(gfx_text_cn_gdi(), "TR12: not on the grid with the GBK rule");
	tr_set(10003, 1, TR_JIA "A", "TR12 grid");
	tr_expect_laid(10003, 1, TR_CE "A", "TR12 grid, same length");
	tr_set(10004, 1, TR_CE "A", "TR12 grid, fresh");
	tr_expect_fresh(10003, 10004, 1, "TR12 grid");
	tr_expect_counts(6, 0, "TR12");
	gk_force_sjis();
}

/* --- TR13 --- */
/* Guards: parts_text_free does not clear set_text: a copy left on release, on a type change and on a load. */
static void tr13_leftover(void)
{
	tr_setup(true);
	xc_track_begin();
	tr_set(10011, 1, "TR13A", "TR13 release");
	tr_set(10011, 1, "TR13A", "TR13 release, kept");
	PE_ReleaseParts(10011);
	tr_set(10012, 1, "TR13B", "TR13 type change");
	parts_get_hgauge(parts_get(10012), 0);
	XC_CHECK(parts_get(10012)->states[0].type == PARTS_HGAUGE, "TR13: the state did not become a gauge");
	tr_set(10013, 1, "TR13C", "TR13 load");
	struct page *saved = NULL;
	XC_CHECK(PE_Save(&saved) && saved, "TR13: PE_Save failed");
	tr_set(10013, 1, "TR13D", "TR13 load, another text");
	if (saved)
		XC_CHECK(PE_Load(&saved), "TR13: PE_Load failed");
	xc_track_end();
	int a = xc_track_strings("TR13A"), b = xc_track_strings("TR13B"), d = xc_track_strings("TR13D");
	printf("  TR13: set texts left: release %d, type change %d, load %d\n", a, b, d);
	XC_CHECK(a == 0 && b == 0 && d == 0, "TR13: a set text left over (release %d, type change %d, load %d)", a,
		 b, d);
	if (saved) {
		delete_page_vars(saved);
		free_page(saved);
	}
}

/* --- TR14 --- */
static void tr14_channel(int i, struct text_style *ts)
{
	switch (i) {
	case 0: ts->color.r ^= 1; break;
	case 1: ts->color.b ^= 1; break;
	case 2: ts->color.a ^= 1; break;
	case 3: ts->edge_color.g ^= 1; break;
	case 4: ts->edge_color.b ^= 1; break;
	case 5: ts->edge_color.a ^= 1; break;
	}
}

/* Guards: the colour compare skips a channel (r, b, a of color and g, b, a of the edge colour, one at a time). */
static void tr14_channels(void)
{
	tr_setup(true);
	static const char *const names[] = { "color.r", "color.b", "color.a", "edge_color.g", "edge_color.b",
		"edge_color.a" };
	char what[64];
	for (int i = 0; i < 6; i++) {
		int no = 10021 + i, ref = 10031 + i;
		snprintf(what, sizeof what, "TR14 %s", names[i]);
		tr_set(no, 1, TR_GBK, what);
		struct parts_text *t = tr_text(no, 1);
		if (t)
			tr14_channel(i, &t->ts);
		tr_expect_laid(no, 1, TR_GBK, what);
		tr14_channel(i, &parts_get_text(parts_get(ref), 0)->ts);
		tr_set(ref, 1, TR_GBK, what);
		tr_expect_fresh(no, ref, 1, what);
	}
	tr_expect_counts(18, 0, "TR14");
}

/* --- TR15 --- */
/* Guards: the global snapshot leaves out gb18030 (changed alone), then cn_gdi (the grid changed alone). */
static void tr15_rule_alone(void)
{
	tr_setup(true);
	tr_set(10041, 1, TR_GBK "hy", "TR15 ain_is_gb18030 alone");
	XC_CHECK(gfx_text_cn_gdi(), "TR15: not on the grid with the GBK rule");
	ain_is_gb18030 = false;
	XC_CHECK(gfx_text_cn_gdi(), "TR15: the grid went with ain_is_gb18030");
	tr_expect_laid(10041, 1, TR_GBK "hy", "TR15 ain_is_gb18030 alone");
	tr_set(10042, 1, TR_GBK "hy", "TR15 ain_is_gb18030 alone, fresh");
	tr_expect_fresh(10041, 10042, 1, "TR15 ain_is_gb18030 alone");
	gk_enable();
	tr_set(10043, 1, TR_GBK "hy", "TR15 the character rule alone");
	void (*set)(int) = (void (*)(int))gk_sym("sys4_set_string_charset");
	if (!set)
		xc_env_fail("no sys4_set_string_charset");
	set(0);
	XC_CHECK(ain_is_gb18030 && !gfx_text_cn_gdi(), "TR15: the character rule alone did not take the grid away");
	tr_expect_laid(10043, 1, TR_GBK "hy", "TR15 the character rule alone");
	tr_set(10044, 1, TR_GBK "hy", "TR15 the character rule alone, fresh");
	tr_expect_fresh(10043, 10044, 1, "TR15 the character rule alone");
	tr_expect_counts(6, 0, "TR15");
	gk_enable();
}

/* --- TR16 --- */
/* Guards: the global snapshot leaves out font_ttf[1]. */
static void tr16_second_font(void)
{
	tr_setup(true);
	struct font *saved = font_ttf[1];
	if (!font_ttf[0] || !saved || font_ttf[0] == saved)
		xc_env_fail("not two fonts loaded");
	for (int grid = 1; grid >= 0; grid--) {
		const char *what = grid ? "TR16 grid" : "TR16 off the grid";
		int no = 10051 + 2 * grid, ref = no + 1;
		if (!grid)
			gk_force_sjis();
		else
			XC_CHECK(gfx_text_cn_gdi(), "TR16: not on the grid with the GBK rule");
		PE_SetPartsFontType(no, 1, 1);
		tr_set(no, 1, TR_GBK "hy", what);
		font_ttf[1] = font_ttf[0];
		tr_expect_laid(no, 1, TR_GBK "hy", what);
		PE_SetPartsFontType(ref, 1, 1);
		tr_set(ref, 1, TR_GBK "hy", what);
		tr_expect_fresh(no, ref, 1, what);
		font_ttf[1] = saved;
	}
	tr_expect_counts(6, 0, "TR16");
	gk_enable();
}

/* --- TR17 --- */
/* Guards: the global snapshot leaves out fnl_path. The path is never opened here: with it set,
 * the layout only reads whether it is NULL (gfx_text_cn_gdi), and the fonts were loaded before. */
static void tr17_fnl_path(void)
{
	static char path_a[] = "tr17-a.fnl", path_b[] = "tr17-b.fnl";
	tr_setup(false);
	if (config.fnl_path)
		xc_env_fail("the probe has an .fnl path");
	tr_set(10061, 1, TR_SJIS, "TR17 SJIS, no path to a path");
	config.fnl_path = path_a;
	XC_CHECK(!gfx_text_cn_gdi(), "TR17: on the grid with the SJIS rule");
	tr_expect_laid(10061, 1, TR_SJIS, "TR17 SJIS, no path to a path");
	tr_set(10062, 1, TR_SJIS, "TR17 SJIS, fresh");
	tr_expect_fresh(10061, 10062, 1, "TR17 SJIS, no path to a path");
	gk_enable();
	tr_set(10063, 1, TR_GBK, "TR17 GBK, a path to another");
	config.fnl_path = path_b;
	XC_CHECK(!gfx_text_cn_gdi(), "TR17: on the grid with an .fnl path");
	tr_expect_laid(10063, 1, TR_GBK, "TR17 GBK, a path to another");
	tr_set(10064, 1, TR_GBK, "TR17 GBK, fresh");
	tr_expect_fresh(10063, 10064, 1, "TR17 GBK, a path to another");
	tr_expect_counts(6, 0, "TR17");
	config.fnl_path = NULL;
	gk_force_sjis();
}

/* --- TR18 --- */
/* Guards: a kept text's size is taken off the grid when it is on it; the spacing makes them differ. */
static void tr18_grid_spacing(void)
{
	tr_setup(true);
	XC_CHECK(gfx_text_cn_gdi(), "TR18: not on the grid with the GBK rule");
	const char *text = TR_GBK "\n" TR_CE "d";
	PE_SetTextCharSpace(10071, 3, 1);
	PE_SetTextCharSpace(10072, 3, 1);
	tr_set(10071, 1, text, "TR18");
	tr_set(10071, 1, text, "TR18 kept");
	tr_set(10072, 1, text, "TR18 fresh");
	tr_expect_same_box(10071, 10072, 1, "TR18");
	tr_expect_fresh(10071, 10072, 1, "TR18");
	tr_expect_kept(10071, 1, text, "TR18 kept again");
	tr_expect_counts(4, 2, "TR18");
	char a[200];
	tr_box(10071, 1, a, sizeof a);
	printf("  TR18: kept on the grid with a spacing of 3: %s\n", a);
}

/* --- TR19 --- */
/* Guards: the text x scale compared as an integer: 1 and 1.25 are the same integer. */
static void tr19_x_scale(void)
{
	tr_setup(false);
	float saved = config.text_x_scale;
	for (int grid = 0; grid < 2; grid++) {
		const char *what = grid ? "TR19 grid" : "TR19 off the grid";
		const char *text = grid ? TR_GBK : TR_SJIS;
		int no = 10081 + 2 * grid, ref = no + 1;
		if (grid) {
			gk_enable();
			XC_CHECK(gfx_text_cn_gdi(), "TR19: not on the grid with the GBK rule");
		}
		config.text_x_scale = 1.0f;
		tr_set(no, 1, text, what);
		config.text_x_scale = 1.25f;
		tr_expect_laid(no, 1, text, what);
		tr_set(ref, 1, text, what);
		tr_expect_fresh(no, ref, 1, what);
	}
	tr_expect_counts(6, 0, "TR19");
	config.text_x_scale = saved;
	gk_force_sjis();
}

/* --- TR20 --- */
/* Guards: kept on the grid, what PE_SetText does besides the lines (parts_text_set_size; the grid size with a
 * spacing is TR18's) with the text surface area, the origin mode and the line space changed after the layout. */
static void tr20_grid_rest(void)
{
	tr_setup(true);
	XC_CHECK(gfx_text_cn_gdi(), "TR20: not on the grid with the GBK rule");
	const char *text = TR_GBK "\n" TR_CE "d";
	tr_set(10091, 1, text, "TR20");
	tr_set(10092, 1, text, "TR20 other");
	for (int no = 10091; no <= 10092; no++) {
		PE_SetPartsTextSurfaceArea(no, 1, 2, 30, 12, 1);
		parts_get(no)->origin_mode = 5;
		parts_get_text(parts_get(no), 0)->line_space = 6;
	}
	tr_expect_kept(10091, 1, text, "TR20 kept");
	tr_set(10092, 1, "x", "TR20 other, another text");
	tr_set(10092, 1, text, "TR20 other, laid out");
	tr_expect_same_box(10091, 10092, 1, "TR20");
	tr_expect_counts(5, 1, "TR20");
}

/* --- TR21 --- */
/* Behaviour only, not a guard of its own: text -> gauge -> text lays the same text out afresh, then keeps it when
 * set again. The gauge reset (parts_state_free) frees the text and zeroes the state, set_text with it, before
 * PE_SetText looks at the type: this case does not test the state type check in parts_text_keep. */
static void tr21_type(void)
{
	tr_setup(true);
	tr_set(10101, 1, TR_GBK, "TR21");
	tr_mark(10101, 1, "TR21");
	struct parts *p = parts_get(10101);
	parts_get_hgauge(p, 0);
	XC_CHECK(p->states[0].type == PARTS_HGAUGE, "TR21: the state did not become a gauge");
	tr_set(10101, 1, TR_GBK, "TR21 a text again");
	XC_CHECK(!tr_marked(10101, 1), "TR21: kept across a state type change");
	tr_set(10102, 1, TR_GBK, "TR21 fresh");
	tr_expect_fresh(10101, 10102, 1, "TR21");
	tr_expect_kept(10101, 1, TR_GBK, "TR21 set again");
	tr_expect_counts(4, 1, "TR21");
}

static int test_text_reuse(void)
{
	static const struct xc_case cases[] = {
		{ "TR1", tr1_same }, { "TR2", tr2_added }, { "TR3", tr3_style }, { "TR4", tr4_states },
		{ "TR5", tr5_aba }, { "TR6", tr6_empty }, { "TR7", tr7_release }, { "TR8", tr8_global },
		{ "TR9", tr9_off }, { "TR9Z", tr9_zero }, { "TR9E", tr9_empty }, { "TR10", tr10_rest },
		{ "TR11", tr11_loaded }, { "TR12", tr12_same_length }, { "TR13", tr13_leftover },
		{ "TR14", tr14_channels }, { "TR15", tr15_rule_alone }, { "TR16", tr16_second_font },
		{ "TR17", tr17_fnl_path }, { "TR18", tr18_grid_spacing }, { "TR19", tr19_x_scale },
		{ "TR20", tr20_grid_rest }, { "TR21", tr21_type },
	};
	return xc_run("TEXT-REUSE", cases, sizeof cases / sizeof cases[0], 60);
}
