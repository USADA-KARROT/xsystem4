/* button-setters: SetButtonText, GetButtonText, SetButtonFontProperty and
 * GetButtonFontProperty of a v14 按鈕 (EPartsType 0), called through their
 * AIN declarations. They read and write the text and the font the pactex
 * loader gives the button (button-text) and, on a change, rebuild its three
 * states as the loader's text does: each state's CG with the text drawn on
 * it by command 7, ／無効 in all three while the button is not enabled.
 *
 * The game's script changes a button's font colour on a mouse enter and
 * leave (black, then white again): it reads the text and goes on only when
 * the text is not "", reads the font, changes its colour and sets it back.
 * The font's values are written in the order of the declaration: Type,
 * Size, R, G, B, BoldWeight, EdgeR, EdgeG, EdgeB, EdgeWeight; colours are
 * bytes (0 .. 255).
 *
 * The expected pictures are button-text's model (bx_model), worked out
 * here from the values the case sets, not read from the engine.
 *
 * Cases (each in its own fork):
 *   BZ1 SetButtonText: the three states are the model of the new text;
 *       GetButtonText gives it; the same text again keeps the states.
 *   BZ2 "" and "\n": the states are the bare CGs; a text after them draws
 *       again.
 *   BZ3 GetButtonText: the pactex text; "" without a 文本 and for a parts
 *       that is not there.
 *   BZ4 GetButtonFontProperty: every value of the pactex; a button without
 *       a text and a missing parts give the defaults (type 0, size 16,
 *       black, no weight, no edge).
 *   BZ5 the colour alone, white to black and back to white (the script's
 *       way: read, change the colour, set): the states are the models, the
 *       text keeps its place and its size, white again is the first picture;
 *       colours out of 0 .. 255 are clamped.
 *   BZ6 a button that is not enabled: a new colour redraws ／無効 in all
 *       three states; enabled again, the three CGs with that colour.
 *   BZ7 PE_Save / PE_Load keep the pixels of a changed button; the text is
 *       not in the save (GetButtonText gives "" after it).
 *   BZ8 engines before v14 (guard): the calls change nothing, GetButtonText
 *       gives "" and GetButtonFontProperty writes nothing.
 *   BZ9 a text of "\n" alone (it draws nothing; GetButtonText gives "\n", so
 *       the script goes on): a black font, set the script's way, rebuilds
 *       none of the three states (the same textures, still the bare CGs) and
 *       GetButtonFontProperty gives the black; a pactex "\n" and a "\n" set
 *       by SetButtonText alike. A text set after it is drawn in black.
 */
#define BZ_TEXT_NEW "\xc8\xfd\xb6\xfe\xd2\xbb"	/* three GBK characters, other than BX_TEXT3 */

struct bz_font { int type, size, r, g, b, er, eg, eb; float bold, edge; };

/* GetButtonFontProperty(Number, wrap<int> Type, Size, R, G, B, wrap<float>
 * BoldWeight, wrap<int> EdgeR, EdgeG, EdgeB, wrap<float> EdgeWeight): each
 * wrap is (page, index) of a page whose slots hold `fill` before. */
static struct bz_font bz_get_font(int no, int fill)
{
	int lib = bu_lib("PartsEngine"), fn = sf_find(lib, "GetButtonFontProperty", 11);
	if (fn < 0) { printf("BUTTON-SETTERS GetButtonFontProperty/11 not declared\n"); fflush(stdout); _exit(CN_ENV_EXIT); }
	int out = bt_array_slot(alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, 10));
	for (int i = 0; i < 10; i++)
		heap[out].page->values[i].i = fill;
	int sp = stack_ptr;
	stack_push(no);
	for (int i = 0; i < 10; i++) {
		stack_push(out);
		stack_push(i);
	}
	hll_call(lib, fn, 0);
	stack_ptr = sp;
	union vm_value *v = heap[out].page->values;
	struct bz_font f = { v[0].i, v[1].i, v[2].i, v[3].i, v[4].i, v[6].i, v[7].i, v[8].i, v[5].f, v[9].f };
	heap_unref(out);
	return f;
}

static void bz_set_font(int no, const struct bz_font *f)
{
	BU_PE("SetButtonFontProperty", BU_I(no), BU_I(f->type), BU_I(f->size), BU_I(f->r), BU_I(f->g), BU_I(f->b),
	      BU_F(f->bold), BU_I(f->er), BU_I(f->eg), BU_I(f->eb), BU_F(f->edge));
}

static void bz_set_text(int no, const char *text)
{
	int s = heap_alloc_string(make_string(text, strlen(text)));
	BU_PE("SetButtonText", BU_I(no), BU_I(s));
	heap_unref(s);
}

/* GetButtonText; "(null)" for no string. */
static char *bz_get_text(int no)
{
	int s = BU_PE("GetButtonText", BU_I(no)).i;
	char *r = strdup(bu_str(s));
	if (s > 0 && heap_index_valid(s) && heap[s].type == VM_STRING)
		heap_unref(s);
	return r;
}

static void bz_expect_text(int no, const char *want, const char *what)
{
	char *got = bz_get_text(no);
	BX_CHECK(!strcmp(got, want), "%s: GetButtonText gives a text of %zu bytes, want %zu", what, strlen(got), strlen(want));
	free(got);
}

static bool bz_font_eq(const struct bz_font *a, const struct bz_font *b)
{
	return a->type == b->type && a->size == b->size && a->r == b->r && a->g == b->g && a->b == b->b
		&& a->er == b->er && a->eg == b->eg && a->eb == b->eb && a->bold == b->bold && a->edge == b->edge;
}

static void bz_expect_font(int no, const struct bz_font *want, const char *what)
{
	struct bz_font f = bz_get_font(no, -7);
	BX_CHECK(bz_font_eq(&f, want),
		 "%s: GetButtonFontProperty gives type %d, size %d, (%d,%d,%d), weight %g, edge (%d,%d,%d) %g; "
		 "want %d, %d, (%d,%d,%d), %g, (%d,%d,%d) %g", what, f.type, f.size, f.r, f.g, f.b, f.bold, f.er, f.eg,
		 f.eb, f.edge, want->type, want->size, want->r, want->g, want->b, want->bold, want->er, want->eg, want->eb,
		 want->edge);
}

/* The box of the pixels of a state that are not the bare CG (from the
 * engine's texture). */
static bool bz_drawn_box(int no, int state, int cg, int box[4], const char *what)
{
	const int w = bx_cg[cg].w, h = bx_cg[cg].h;
	uint8_t *px = bx_state_pixels(no, state, w, h, what);
	if (!px)
		return false;
	box[0] = box[1] = 1 << 20;
	box[2] = box[3] = -1;
	for (int i = 0; i < w * h; i++) {
		if (!memcmp(px + i * 4, bx_cg[cg].px + i * 4, 4))
			continue;
		const int x = i % w, y = i / w;
		box[0] = x < box[0] ? x : box[0]; box[1] = y < box[1] ? y : box[1];
		box[2] = x > box[2] ? x : box[2]; box[3] = y > box[3] ? y : box[3];
	}
	free(px);
	return box[2] >= 0;
}

/* One activity of buttons; the numbers in no[]. False when one is missing. */
static bool bz_load(const char *act_name, int n, const char *const *names, const struct bx_btn *const *b, int *no)
{
	struct ex_tree *kids;
	struct ex *e = lb_activity(act_name, n, &kids);
	for (int i = 0; i < n; i++)
		kids->children[i] = bx_node(names[i], 40 + 150 * i, 100, b[i]);
	int act = bx_load(act_name, e);
	bool all = true;
	for (int i = 0; i < n; i++)
		all = (no[i] = bx_no(act, names[i])) && all;
	heap_unref(act);
	return all;
}

/* The font of a bx_btn as the getter gives it (the pactex's edge colour is 9, 8, 7). */
static struct bz_font bz_font_of(const struct bx_btn *b)
{
	return (struct bz_font){ 0, b->size, b->rgb[0], b->rgb[1], b->rgb[2], 9, 8, 7, b->bold, (float)b->edge };
}

static const struct bx_btn bz_lit = { .cg = "bx" BX_SLASH "btn", .text = BX_TEXT2, .size = 20, .pos = 5, .char_space = -1,
	.line_space = 12, .bold = 0.5f, .edge = 2, .rgb = { 250, 240, 230 } };
static const struct bx_btn bz_white = { .cg = "bx" BX_SLASH "btn", .text = BX_TEXT3, .size = 16, .pos = 5,
	.line_space = 6, .edge = 1, .rgb = { 255, 255, 255 } };

/* --- BZ1 --- */
static void bz_text(void)
{
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersText", 1, (const char *[]){ "Lit" }, (const struct bx_btn *[]){ &bz_lit }, &no))
		return;
	bx_expect(no, &bz_lit, BX_N, BX_ON, BX_DOWN, "BZ1 the pactex text");
	bz_set_text(no, BZ_TEXT_NEW);
	struct bx_btn want = bz_lit;
	want.text = BZ_TEXT_NEW;
	bx_expect(no, &want, BX_N, BX_ON, BX_DOWN, "BZ1 after SetButtonText");
	bz_expect_text(no, BZ_TEXT_NEW, "BZ1");
	/* The same text again: nothing is rebuilt (the textures stay). */
	struct parts *p = parts_try_get(no);
	unsigned handles[3];
	for (int i = 0; i < 3; i++)
		handles[i] = p->states[i].common.texture.handle;
	bz_set_text(no, BZ_TEXT_NEW);
	for (int i = 0; i < 3; i++)
		BX_CHECK(p->states[i].common.texture.handle == handles[i], "BZ1: the same text again rebuilt state %d", i + 1);
	bx_expect(no, &want, BX_N, BX_ON, BX_DOWN, "BZ1 the same text again");
	printf("BZ1 checked\n");
}

/* --- BZ2 --- */
static void bz_nothing(void)
{
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersNothing", 1, (const char *[]){ "Lit" }, (const struct bx_btn *[]){ &bz_lit }, &no))
		return;
	static const struct bx_btn bare = { .cg = "bx" BX_SLASH "btn" };
	bz_set_text(no, "");
	bx_expect(no, &bare, BX_N, BX_ON, BX_DOWN, "BZ2 \"\"");
	bz_expect_text(no, "", "BZ2 \"\"");
	bz_set_text(no, "\n");
	bx_expect(no, &bare, BX_N, BX_ON, BX_DOWN, "BZ2 \"\\n\"");
	bz_expect_text(no, "\n", "BZ2 \"\\n\"");
	bz_set_text(no, BX_TEXT2);
	bx_expect(no, &bz_lit, BX_N, BX_ON, BX_DOWN, "BZ2 a text again");
	printf("BZ2 checked\n");
}

/* --- BZ3 --- */
static void bz_get_texts(void)
{
	bx_setup(true);
	static const struct bx_btn none = { .cg = "bx" BX_SLASH "btn", .size = 16, .pos = 5 };
	int no[2];
	if (!bz_load("ButtonSettersGetText", 2, (const char *[]){ "Lit", "None" }, (const struct bx_btn *[]){ &bz_lit, &none }, no))
		return;
	bz_expect_text(no[0], BX_TEXT2, "BZ3 the pactex text");
	bz_expect_text(no[1], "", "BZ3 no 文本");
	bz_expect_text(9990, "", "BZ3 a missing parts");
	BX_CHECK(!parts_try_get(9990), "BZ3: GetButtonText made the missing parts");
	printf("BZ3 checked\n");
}

/* --- BZ4 --- */
static void bz_get_fonts(void)
{
	bx_setup(true);
	static const struct bx_btn none = { .cg = "bx" BX_SLASH "btn", .no_font = true };
	int no[3];
	if (!bz_load("ButtonSettersGetFont", 3, (const char *[]){ "Lit", "White", "None" },
		     (const struct bx_btn *[]){ &bz_lit, &bz_white, &none }, no))
		return;
	struct bz_font lit = bz_font_of(&bz_lit), white = bz_font_of(&bz_white);
	BX_CHECK(lit.size == 20 && lit.r == 250 && lit.bold == 0.5f && lit.edge == 2.0f, "BZ4: the expected font is not the pactex's");
	bz_expect_font(no[0], &lit, "BZ4 the pactex font");
	bz_expect_font(no[1], &white, "BZ4 a white font");
	static const struct bz_font defaults = { .size = 16 };
	bz_expect_font(no[2], &defaults, "BZ4 no 文本");
	bz_expect_font(9990, &defaults, "BZ4 a missing parts");
	printf("BZ4 checked\n");
}

/* --- BZ5 --- */
static void bz_colour(void)
{
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersColour", 1, (const char *[]){ "White" }, (const struct bx_btn *[]){ &bz_white }, &no))
		return;
	bx_expect(no, &bz_white, BX_N, BX_ON, BX_DOWN, "BZ5 white");
	int white_box[3][4], box[4];
	static const int ids[3] = { BX_N, BX_ON, BX_DOWN };
	for (int i = 0; i < 3; i++)
		BX_CHECK(bz_drawn_box(no, i, ids[i], white_box[i], "BZ5 white"), "BZ5: white draws nothing on state %d", i + 1);
	/* the script: the text is not "", read the font, black, set it */
	char *t = bz_get_text(no);
	BX_CHECK(t[0], "BZ5: GetButtonText gives \"\"");
	free(t);
	struct bz_font f = bz_get_font(no, -7);
	f.r = f.g = f.b = 0;
	bz_set_font(no, &f);
	struct bx_btn black = bz_white;
	black.rgb[0] = black.rgb[1] = black.rgb[2] = 0;
	bx_expect(no, &black, BX_N, BX_ON, BX_DOWN, "BZ5 black");
	for (int i = 0; i < 3; i++) {
		bool drawn = bz_drawn_box(no, i, ids[i], box, "BZ5 black");
		BX_CHECK(drawn && !memcmp(box, white_box[i], sizeof box),
			 "BZ5: state %d's text is at (%d,%d)-(%d,%d) in black, (%d,%d)-(%d,%d) in white", i + 1, box[0], box[1],
			 box[2], box[3], white_box[i][0], white_box[i][1], white_box[i][2], white_box[i][3]);
	}
	struct bz_font fb = bz_font_of(&black);
	bz_expect_font(no, &fb, "BZ5 black");
	/* and white again: the first picture */
	f = bz_get_font(no, -7);
	f.r = f.g = f.b = 255;
	bz_set_font(no, &f);
	bx_expect(no, &bz_white, BX_N, BX_ON, BX_DOWN, "BZ5 white again");
	/* clamped: the text's colour, then the edge's (the model draws the
	 * pactex's edge colour only, so the second is checked by the getter) */
	struct bz_font c = bz_font_of(&bz_white);
	c.r = 300; c.g = -5; c.b = 128;
	bz_set_font(no, &c);
	struct bx_btn clamped = bz_white;
	clamped.rgb[0] = 255; clamped.rgb[1] = 0; clamped.rgb[2] = 128;
	struct bz_font fc = bz_font_of(&clamped);
	bz_expect_font(no, &fc, "BZ5 a clamped colour");
	bx_expect(no, &clamped, BX_N, BX_ON, BX_DOWN, "BZ5 a clamped colour");
	c = fc;
	c.er = 999; c.eg = -1; c.eb = 7;
	bz_set_font(no, &c);
	fc.er = 255; fc.eg = 0; fc.eb = 7;
	bz_expect_font(no, &fc, "BZ5 a clamped edge colour");
	printf("BZ5 checked\n");
}

/* --- BZ6 --- */
static void bz_disabled(void)
{
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersDisabled", 1, (const char *[]){ "White" }, (const struct bx_btn *[]){ &bz_white }, &no))
		return;
	BU_PE("SetButtonEnable", BU_I(no), BU_I(0));
	bx_expect(no, &bz_white, BX_OFF, BX_OFF, BX_OFF, "BZ6 disabled, white");
	struct bz_font f = bz_get_font(no, -7);
	f.r = f.g = f.b = 0;
	bz_set_font(no, &f);
	struct bx_btn black = bz_white;
	black.rgb[0] = black.rgb[1] = black.rgb[2] = 0;
	bx_expect(no, &black, BX_OFF, BX_OFF, BX_OFF, "BZ6 disabled, black");
	BU_PE("SetButtonEnable", BU_I(no), BU_I(1));
	bx_expect(no, &black, BX_N, BX_ON, BX_DOWN, "BZ6 enabled again, black");
	printf("BZ6 checked\n");
}

/* --- BZ7 --- */
static void bz_save(void)
{
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersSave", 1, (const char *[]){ "White" }, (const struct bx_btn *[]){ &bz_white }, &no))
		return;
	struct bz_font f = bz_get_font(no, -7);
	f.r = f.g = f.b = 0;
	bz_set_font(no, &f);
	bz_set_text(no, BZ_TEXT_NEW);
	struct bx_btn want = bz_white;
	want.text = BZ_TEXT_NEW;
	want.rgb[0] = want.rgb[1] = want.rgb[2] = 0;
	bx_expect(no, &want, BX_N, BX_ON, BX_DOWN, "BZ7 before the save");
	PE_UpdateComponent(0);
	struct page *saved = NULL;
	BX_CHECK(PE_Save(&saved) && saved, "BZ7: PE_Save failed");
	if (!saved)
		return;
	BX_CHECK(ca_save_version(saved) == 14, "BZ7: the save is XPE v%d, want 14", ca_save_version(saved));
	BX_CHECK(PE_Load(&saved), "BZ7: PE_Load failed");
	PE_UpdateComponent(0);
	ca_free_buffer(saved);
	bx_expect(no, &want, BX_N, BX_ON, BX_DOWN, "BZ7 after PE_Load");
	bz_expect_text(no, "", "BZ7 after PE_Load (the text is not saved)");
	printf("BZ7 checked\n");
}

/* --- BZ8 --- */
static void bz_v13(void)
{
	ain->version = 13;
	bx_setup(true);
	int no;
	if (!bz_load("ButtonSettersOld", 1, (const char *[]){ "White" }, (const struct bx_btn *[]){ &bz_white }, &no))
		return;
	static const struct bx_btn bare = { .cg = "bx" BX_SLASH "btn" };
	bz_set_text(no, BZ_TEXT_NEW);
	struct bz_font f = bz_font_of(&bz_white);
	bz_set_font(no, &f);
	bx_expect(no, &bare, BX_N, BX_ON, BX_DOWN, "BZ8 an engine before v14");
	bz_expect_text(no, "", "BZ8 an engine before v14");
	struct bz_font got = bz_get_font(no, -7);
	BX_CHECK(got.type == -7 && got.size == -7 && got.r == -7 && got.eb == -7,
		 "BZ8: GetButtonFontProperty wrote %d, %d, %d, %d; want -7 (untouched)", got.type, got.size, got.r, got.eb);
	printf("BZ8 checked\n");
}

/* --- BZ9 --- */
static void bz_newline_font(void)
{
	bx_setup(true);
	struct bx_btn nl = bz_white;
	nl.text = "\n";
	int no[2];
	if (!bz_load("ButtonSettersNewLine", 2, (const char *[]){ "NewLine", "White" },
		     (const struct bx_btn *[]){ &nl, &bz_white }, no))
		return;
	/* the second gets its "\n" from SetButtonText */
	bz_set_text(no[1], "\n");
	static const struct bx_btn bare = { .cg = "bx" BX_SLASH "btn" };
	static const char *const what[2] = { "BZ9 a pactex \"\\n\"", "BZ9 a \"\\n\" set by SetButtonText" };
	for (int k = 0; k < 2; k++) {
		bx_expect(no[k], &bare, BX_N, BX_ON, BX_DOWN, what[k]);
		struct parts *p = parts_try_get(no[k]);
		BX_CHECK(p, "%s: no parts", what[k]);
		if (!p)
			continue;
		unsigned handles[3];
		for (int i = 0; i < 3; i++)
			handles[i] = p->states[i].common.texture.handle;
		/* the script: the text is not "", read the font, black, set it */
		char *t = bz_get_text(no[k]);
		BX_CHECK(!strcmp(t, "\n"), "%s: GetButtonText gives a text of %zu bytes, want \"\\n\"", what[k], strlen(t));
		free(t);
		struct bz_font f = bz_get_font(no[k], -7);
		f.r = f.g = f.b = 0;
		bz_set_font(no[k], &f);
		for (int i = 0; i < 3; i++)
			BX_CHECK(p->states[i].common.texture.handle == handles[i], "%s: a black font rebuilt state %d", what[k],
				 i + 1);
		bx_expect(no[k], &bare, BX_N, BX_ON, BX_DOWN, what[k]);
		struct bx_btn black = bz_white;
		black.rgb[0] = black.rgb[1] = black.rgb[2] = 0;
		struct bz_font fb = bz_font_of(&black);
		bz_expect_font(no[k], &fb, what[k]);
		/* a text after it is drawn with the font kept */
		bz_set_text(no[k], BX_TEXT3);
		bx_expect(no[k], &black, BX_N, BX_ON, BX_DOWN, what[k]);
	}
	printf("BZ9 checked\n");
}

static int test_button_setters(void)
{
	static const struct { const char *name; void (*fn)(void); } cases[] = {
		{ "BZ1", bz_text }, { "BZ2", bz_nothing }, { "BZ3", bz_get_texts }, { "BZ4", bz_get_fonts },
		{ "BZ5", bz_colour }, { "BZ6", bz_disabled }, { "BZ7", bz_save }, { "BZ8", bz_v13 },
		{ "BZ9", bz_newline_font },
	};
	const int n = sizeof(cases) / sizeof(cases[0]);
	int failed = 0, env = 0;
	for (int i = 0; i < n; i++) {
		bx_case = cases[i].fn;
		int r = cn_fork_case(cases[i].name, bx_case_body, &bx_failures);
		failed += r == 1;
		env += r == 2;
	}
	if (env) {
		printf("BUTTON-SETTERS ENVIRONMENT FAILURE: %d of %d cases could not run, %d failed\n", env, n, failed);
		return 2;
	}
	printf("BUTTON-SETTERS %s: %d of %d cases failed\n", failed ? "FAIL" : "PASS", failed, n);
	return failed ? 1 : 0;
}
