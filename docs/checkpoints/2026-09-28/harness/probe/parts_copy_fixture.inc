/* parts-copy: SaveParts, LoadParts, ClearChild and InsertChild (v14), called
 * through their AIN declarations, and the copy of a parts a script makes with
 * them (pq_copy): the index in the parent, the children, no parent, no
 * children, save, load as another number, the children back, the parent back
 * at the index.
 *
 * The expected pictures are button-text's model (bx_model), worked out here
 * from the values the case sets; the other expected values are the constants
 * the case sets.
 *
 * Cases (each in its own fork):
 *   PQ1 the whole copy: the copy has the model's three states, no parent but
 *       the layer's root, no children, no unique ID and no delegate; the
 *       template has its picture, its place in the parent and its children in
 *       their order.
 *   PQ2 the copy is a parts of its own: position, text, font colour, enable
 *       flag and show of the copy leave the template alone, and the reverse;
 *       the copy's new text has the model's three states.
 *   PQ3 copies put into a vertical box: placed one below the other in the
 *       order of the insertions; InsertChild moves one inside the box.
 *   PQ4 thirty copies made and released, three rounds: the number of parts
 *       and the live heap slots do not grow.
 *   PQ5 the values beside the states: sound names, reverse, sub colour mode,
 *       edit hidden, CG deforms, user component data, wheel, speed-up, clip
 *       area, clipper and show link numbers, margins, draggable, motions, a
 *       numeral's values; a hovered template gives a copy in its normal state.
 *   PQ6 calls that cannot be done: missing parts, a layer's root, no array,
 *       data that is empty, foreign, cut, changed or of another version,
 *       numbers that are no parts': false, nothing made, nothing changed.
 *       A number that is in use is taken over.
 *   PQ7 ClearChild and InsertChild: places at, below 0 and past the end, in
 *       the same parent, from another; a missing parts, itself, an ancestor
 *       and a layer's root do nothing.
 *   PQ8 PE_Save / PE_Load after a copy: the pixels of both, and their place.
 *   PQ9 engines before v14 (guard): false and nothing changed.
 */
#define PQ_NEW "\xc8\xfd\xb6\xfe\xd2\xbb"	/* three GBK characters, other than BX_TEXT3 */
#define PQ_MISSING 7700

static const struct bx_btn pq_btn = { .cg = "bx" BX_SLASH "btn", .text = BX_TEXT2, .size = 20, .pos = 5, .char_space = -1,
	.line_space = 12, .bold = 0.5f, .edge = 2, .rgb = { 250, 240, 230 } };

static int pq_array(void) { return bt_array_slot(NULL); }
static bool pq_save(int no, int slot) { return BU_PE("SaveParts", BU_I(no), BU_I(slot)).i; }
static bool pq_load(int no, int slot) { return BU_PE("LoadParts", BU_I(no), BU_I(slot)).i; }
static void pq_clear(int no) { BU_PE("ClearChild", BU_I(no)); }
static void pq_insert(int no, int index, int child) { BU_PE("InsertChild", BU_I(no), BU_I(index), BU_I(child)); }
static int pq_index(int no, int child) { return BU_PE("GetChildIndex", BU_I(no), BU_I(child)).i; }

static int pq_count(void)
{
	int n = 0;
	struct parts *p;
	PARTS_LIST_FOREACH(p)
		n++;
	return n;
}

static int pq_words(int slot) { return heap[slot].page ? heap[slot].page->nr_vars : 0; }

/* The children are exactly these, in this order. */
static void pq_children(int no, int n, const int *want, const char *what)
{
	int got = lr_nchild(no);
	BX_CHECK(got == n, "%s: %d children, want %d", what, got, n);
	for (int i = 0; i < n && i < got; i++) {
		BX_CHECK(lr_child(no, i) == want[i], "%s: child %d is %d, want %d", what, i, lr_child(no, i), want[i]);
		BX_CHECK(parts_get(want[i])->parent == parts_get(no), "%s: child %d does not have it as its parent", what, i);
	}
}

/* A copy of `no` as the number `to`, in the script's order of calls. */
static bool pq_copy(int no, int to)
{
	int parent = lr_parent(no), kids[8];
	int index = parent > 0 ? pq_index(parent, no) : -1;
	int n = lr_nchild(no);
	for (int i = 0; i < n && i < 8; i++)
		kids[i] = lr_child(no, i);
	lr_set_parent(no, 0);
	pq_clear(no);
	int data = pq_array();
	bool ok = pq_save(no, data) && pq_load(to, data);
	heap_unref(data);
	for (int i = 0; i < n && i < 8; i++)
		BU_PE("AddChild", BU_I(no), BU_I(kids[i]));
	if (parent > 0 && index >= 0)
		pq_insert(parent, index, no);
	return ok;
}

/* The library's initialization, which the probe does not run, turns on the
 * controllers of a v14 engine. */
static void pq_setup(void)
{
	extern bool parts_multi_controller;
	parts_multi_controller = true;
	bx_setup(true);
}

static bool pq_setup_button(int *no)
{
	pq_setup();
	return bz_load("PartsCopy", 1, (const char *[]){ "Template" }, (const struct bx_btn *[]){ &pq_btn }, no);
}

static void pq_expect_at(int no, int x, int y, const char *what)
{
	struct parts *p = parts_try_get(no);
	BX_CHECK(p && p->global.pos.x == x && p->global.pos.y == y, "%s is at (%d,%d), want (%d,%d)", what,
		 p ? p->global.pos.x : -9999, p ? p->global.pos.y : -9999, x, y);
}

/* --- PQ1 --- */
static void pq_whole(void)
{
	enum { P = 5000, A, B, C1, C2, COPY };
	int no;
	if (!pq_setup_button(&no))
		return;
	parts_get(P);
	PE_SetPos(P, 30, 20);
	for (int i = A; i <= C2; i++)
		parts_get(i);
	lr_set_parent(A, P);
	lr_set_parent(no, P);
	lr_set_parent(B, P);
	lr_set_parent(C1, no);
	lr_set_parent(C2, no);
	PE_SetPos(no, 40, 100);
	parts_get(no)->unique_id = 4321;
	PE_SetDelegateIndex(no, 77);
	PE_UpdateComponent(0);
	pq_expect_at(no, 70, 120, "PQ1 the template");
	const int parts = pq_count();
	BX_CHECK(pq_copy(no, COPY), "PQ1: the copy failed");
	BX_CHECK(pq_count() == parts + 1, "PQ1: %d parts after the copy, want %d", pq_count(), parts + 1);
	if (!parts_try_get(COPY))
		return;
	PE_UpdateComponent(0);
	bx_expect(COPY, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ1 the copy");
	int text[4];
	BX_CHECK(bz_drawn_box(COPY, 0, BX_N, text, "PQ1 the copy"), "PQ1: the copy has no text on it");
	pq_children(COPY, 0, NULL, "PQ1 the copy");
	struct parts *c = parts_get(COPY), *t = parts_get(no);
	BX_CHECK(c->parent && parts_is_controller_root(c->parent) && c->controller_no == t->controller_no,
		 "PQ1: the copy does not hang under the template's layer");
	BX_CHECK(pq_index(P, COPY) < 0, "PQ1: the copy is a child of the template's parent");
	BX_CHECK(!c->unique_id && c->delegate_index == -1, "PQ1: the copy has the unique ID %d and the delegate %d", c->unique_id,
		 c->delegate_index);
	pq_expect_at(COPY, 40, 100, "PQ1 the copy (without a parent)");
	bz_expect_text(COPY, BX_TEXT2, "PQ1 the copy");
	struct bz_font f = bz_font_of(&pq_btn);
	bz_expect_font(COPY, &f, "PQ1 the copy");
	/* the template is as it was */
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ1 the template after the copy");
	pq_children(P, 3, (int[]){ A, no, B }, "PQ1 the parent");
	pq_children(no, 2, (int[]){ C1, C2 }, "PQ1 the template");
	pq_expect_at(no, 70, 120, "PQ1 the template after the copy");
	BX_CHECK(t->unique_id == 4321 && t->delegate_index == 77, "PQ1: the template lost its unique ID or its delegate");
	printf("PQ1 checked\n");
}

/* --- PQ2 --- */
static void pq_own(void)
{
	enum { COPY = 5100 };
	int no;
	if (!pq_setup_button(&no))
		return;
	BX_CHECK(pq_copy(no, COPY), "PQ2: the copy failed");
	if (!parts_try_get(COPY))
		return;
	PE_SetPos(COPY, 300, 250);
	PE_SetShow(no, false);
	bz_set_text(COPY, PQ_NEW);
	PE_UpdateComponent(0);
	struct bx_btn want = pq_btn;
	want.text = PQ_NEW;
	bx_expect(COPY, &want, BX_N, BX_ON, BX_DOWN, "PQ2 the copy with a new text");
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ2 the template");
	bz_expect_text(no, BX_TEXT2, "PQ2 the template");
	pq_expect_at(COPY, 300, 250, "PQ2 the copy");
	pq_expect_at(no, 40, 100, "PQ2 the template");
	BX_CHECK(parts_get(COPY)->global.show && !parts_get(no)->global.show, "PQ2: hiding the template shows %d and the copy %d",
		 parts_get(no)->global.show, parts_get(COPY)->global.show);
	struct bz_font f = bz_get_font(COPY, -7);
	f.r = f.g = f.b = 0;
	bz_set_font(COPY, &f);
	want.rgb[0] = want.rgb[1] = want.rgb[2] = 0;
	bx_expect(COPY, &want, BX_N, BX_ON, BX_DOWN, "PQ2 the copy in black");
	BU_PE("SetButtonEnable", BU_I(COPY), BU_I(0));
	bx_expect(COPY, &want, BX_OFF, BX_OFF, BX_OFF, "PQ2 the copy disabled");
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ2 the template after the copy's changes");
	BX_CHECK(BU_PE("IsButtonEnable", BU_I(no)).i == 1, "PQ2: disabling the copy disabled the template");
	/* a copy of the disabled copy is disabled, and can be enabled */
	BX_CHECK(pq_copy(COPY, COPY + 1), "PQ2: the second copy failed");
	bx_expect(COPY + 1, &want, BX_OFF, BX_OFF, BX_OFF, "PQ2 a copy of a disabled button");
	BX_CHECK(!BU_PE("IsButtonEnable", BU_I(COPY + 1)).i, "PQ2: the copy of a disabled button is enabled");
	BU_PE("SetButtonEnable", BU_I(COPY + 1), BU_I(1));
	bx_expect(COPY + 1, &want, BX_N, BX_ON, BX_DOWN, "PQ2 it enabled again");
	/* without the template the copy goes on */
	PE_ReleaseParts(no);
	bx_expect(COPY, &want, BX_OFF, BX_OFF, BX_OFF, "PQ2 the copy without its template");
	printf("PQ2 checked\n");
}

/* --- PQ3 --- */
static void pq_box(void)
{
	enum { COPY = 5200, H = 44 };	/* H: the height of the button's normal CG */
	pq_setup();
	struct ex_tree *kids;
	struct ex *e = lb_activity("PartsCopyBox", 2, &kids);
	kids->children[0] = bx_node("Template", 40, 100, &pq_btn);
	struct lb_place pl = { 500, 60, 1 };
	kids->children[1] = lb_box("Box", &pl, PARTS_LAYOUT_VERTICAL, 1, 0);
	int act = bx_load("PartsCopyBox", e);
	int no = bx_no(act, "Template"), box = bx_no(act, "Box");
	heap_unref(act);
	if (!no || !box)
		return;
	for (int i = 0; i < 4; i++) {
		BX_CHECK(pq_copy(no, COPY + i), "PQ3: copy %d failed", i);
		lr_set_parent(COPY + i, box);
	}
	PE_SetShow(no, false);
	PE_UpdateComponent(0);
	for (int i = 0; i < 4; i++) {
		pq_expect_at(COPY + i, 500, 60 + i * H, "PQ3 a copy in the box");
		bx_expect(COPY + i, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ3 a copy in the box");
	}
	/* the last one to the second place */
	pq_insert(box, 1, COPY + 3);
	PE_UpdateComponent(0);
	pq_children(box, 4, (int[]){ COPY, COPY + 3, COPY + 1, COPY + 2 }, "PQ3 after InsertChild");
	for (int i = 0; i < 4; i++)
		pq_expect_at(lr_child(box, i), 500, 60 + i * H, "PQ3 a copy after InsertChild");
	/* and all of them out */
	pq_clear(box);
	pq_children(box, 0, NULL, "PQ3 after ClearChild");
	printf("PQ3 checked\n");
}

/* --- PQ4 --- */
static void pq_many(void)
{
	enum { COPY = 5300, NR = 30 };
	int no;
	if (!pq_setup_button(&no))
		return;
	const int parts = pq_count();
	const size_t slots = live_slots();
	for (int round = 0; round < 3; round++) {
		for (int i = 0; i < NR; i++)
			BX_CHECK(pq_copy(no, COPY + i), "PQ4: round %d, copy %d failed", round, i);
		BX_CHECK(pq_count() == parts + NR, "PQ4: %d parts with the copies, want %d", pq_count(), parts + NR);
		PE_UpdateComponent(0);
		bx_expect(COPY + NR - 1, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ4 the last copy");
		for (int i = 0; i < NR; i++)
			PE_ReleaseParts(COPY + i);
		BX_CHECK(pq_count() == parts, "PQ4: %d parts after round %d, want %d", pq_count(), round, parts);
		BX_CHECK(live_slots() == slots, "PQ4: %zu live slots after round %d, want %zu", live_slots(), round, slots);
	}
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ4 the template");
	printf("PQ4 checked\n");
}

/* --- PQ5 --- */
static void pq_values(void)
{
	enum { COPY = 5400, NUM, NUM_COPY, LINK, CLIPPER };
	int no;
	if (!pq_setup_button(&no))
		return;
	parts_get(LINK);
	parts_get(CLIPPER);
	static const char *const sounds[PARTS_NR_SOUND_NAMES] = { NULL, "one", "two", "three" };
	struct parts *t = parts_get(no);
	for (int i = 1; i < PARTS_NR_SOUND_NAMES; i++)
		parts_set_sound_name(t, i, sounds[i], strlen(sounds[i]));
	parts_set_reverse(t, true, false);
	parts_set_sub_color_mode(t, true);
	parts_set_message_window_effect_link(t, true);
	parts_set_show_link(t, LINK);
	parts_uc_data_set(t, "key", "value");
	parts_uc_data_set(t, "empty", "");
	t->cg_deform[0] = 1; t->cg_deform[1] = 2; t->cg_deform[2] = 3;
	t->wheelable = t->speed_up_disabled = t->pixel_hittest = t->want_save = true;
	t->pass_cursor = t->draggable = true;
	t->alpha_clipper_parts_no = CLIPPER;
	t->clip_enabled = true;
	t->clip_area = (Rectangle){ 1, 2, 30, 40 };
	t->margin_top = 5; t->margin_bottom = 6; t->margin_left = 7; t->margin_right = 8;
	PE_SetAlpha(no, 99);
	PE_AddMotionPos(no, 40, 100, 90, 160, 0, 500);
	/* under the cursor, showing its on-cursor state */
	t->is_hovered = true;
	t->hover_time = 1234;
	t->state = PARTS_STATE_HOVERED;
	BX_CHECK(pq_copy(no, COPY), "PQ5: the copy failed");
	struct parts *c = parts_try_get(COPY);
	if (!c)
		return;
	for (int i = 0; i < PARTS_NR_SOUND_NAMES; i++) {
		const char *got = c->sound_names[i] ? c->sound_names[i]->text : NULL;
		BX_CHECK(got == sounds[i] || (got && sounds[i] && !strcmp(got, sounds[i])), "PQ5: sound name %d is %s", i,
			 got ? got : "none");
	}
	BX_CHECK(c->local.reverse_lr && !c->local.reverse_tb, "PQ5: the reverse flags are %d %d", c->local.reverse_lr,
		 c->local.reverse_tb);
	BX_CHECK(c->sub_color_mode && c->message_window_effect_link && c->wheelable && c->speed_up_disabled && c->pixel_hittest
		 && c->want_save && c->pass_cursor && c->draggable && !c->edit_hidden, "PQ5: a flag was not copied");
	BX_CHECK(c->cg_deform[0] == 1 && c->cg_deform[1] == 2 && c->cg_deform[2] == 3, "PQ5: the CG deforms are %d %d %d",
		 c->cg_deform[0], c->cg_deform[1], c->cg_deform[2]);
	BX_CHECK(c->linked_to == LINK && c->linked_from == -1 && c->alpha_clipper_parts_no == CLIPPER,
		 "PQ5: linked to %d, from %d, clipped by %d", c->linked_to, c->linked_from, c->alpha_clipper_parts_no);
	BX_CHECK(c->clip_enabled && c->clip_area.x == 1 && c->clip_area.y == 2 && c->clip_area.w == 30 && c->clip_area.h == 40,
		 "PQ5: the clip area was not copied");
	BX_CHECK(c->margin_top == 5 && c->margin_bottom == 6 && c->margin_left == 7 && c->margin_right == 8,
		 "PQ5: the margins were not copied");
	BX_CHECK(c->local.alpha == 99, "PQ5: alpha %d, want 99", c->local.alpha);
	const char *v = parts_uc_data_get(c, "key"), *w = parts_uc_data_get(c, "empty");
	BX_CHECK(c->nr_uc_data == 4 && v && !strcmp(v, "value") && w && !w[0], "PQ5: the user component data were not copied");
	const struct parts_motion *m = TAILQ_FIRST(&c->motion);
	BX_CHECK(m && m != TAILQ_FIRST(&t->motion) && m->end_time == 500 && !TAILQ_NEXT(m, entry), "PQ5: the motion was not copied");
	BX_CHECK(!c->is_hovered && !c->hover_time && c->state == PARTS_STATE_DEFAULT, "PQ5: the copy is in state %d, hovered %d",
		 c->state, c->is_hovered);
	BX_CHECK(t->is_hovered && t->state == PARTS_STATE_HOVERED, "PQ5: the template lost its hover");
	/* edit hidden shows nothing */
	parts_set_edit_hidden(t, true);
	BX_CHECK(pq_copy(no, COPY) && parts_get(COPY)->edit_hidden, "PQ5: the edit hidden flag was not copied");
	/* a numeral */
	struct parts_numeral *num = parts_get_numeral(parts_get(NUM), 0);
	num->num = 407;
	num->show_type = PARTS_NUMERAL_SHOW_FONT;
	num->zero_pad = true;
	num->font.size = 14;
	for (int i = 0; i < 12; i++)
		num->cg_widths[i] = 20 + i;
	BX_CHECK(pq_copy(NUM, NUM_COPY), "PQ5: the copy of a numeral failed");
	struct parts *nc = parts_try_get(NUM_COPY);
	BX_CHECK(nc && nc->states[0].type == PARTS_NUMERAL, "PQ5: the copy of a numeral is none");
	if (nc && nc->states[0].type == PARTS_NUMERAL) {
		num = &nc->states[0].num;
		BX_CHECK(num->num == 407 && num->show_type == PARTS_NUMERAL_SHOW_FONT && num->zero_pad && num->font.size == 14
			 && num->cg_widths[0] == 20 && num->cg_widths[11] == 31, "PQ5: the numeral's values were not copied");
	}
	printf("PQ5 checked\n");
}

/* --- PQ6 --- */
/* The header: "PCPY" and a 0, the version, the number of words, the checksum. */
static int pq_sum(const struct page *p)
{
	uint32_t sum = 0;
	for (int i = 8; i < p->nr_vars; i++)
		sum = (sum ^ (uint32_t)p->values[i].i) * 16777619u;
	return (int)sum;
}

/* LoadParts of a page of the case's own: false, and no parts made. */
static void pq_refused(struct page *page, int no, const char *what)
{
	int slot = bt_array_slot(page), before = pq_count();
	BX_CHECK(!pq_load(no, slot), "%s: LoadParts gave true", what);
	BX_CHECK(pq_count() == before && !parts_try_get(no), "%s: LoadParts made a parts", what);
	heap_unref(slot);
}

static struct page *pq_page(const struct page *from, int words)
{
	struct page *p = alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, words);
	p->array.rank = 1;
	for (int i = 0; i < words; i++)
		p->values[i].i = from && i < from->nr_vars ? from->values[i].i : 0;
	return p;
}

static void pq_refusals(void)
{
	enum { COPY = 5500 };
	int no;
	if (!pq_setup_button(&no))
		return;
	const int root = parts_get(no)->controller_no, parts = pq_count();
	int data = pq_array();
	/* saving what is not there */
	BX_CHECK(!pq_save(PQ_MISSING, data) && !pq_save(0, data) && !pq_save(-3, data) && !pq_save(root, data),
		 "PQ6: SaveParts of a missing parts or a layer gave true");
	BX_CHECK(!pq_words(data) && !parts_try_get(PQ_MISSING), "PQ6: a refused SaveParts wrote data or made a parts");
	int text = heap_alloc_string(make_string("x", 1));
	BX_CHECK(!pq_save(no, text) && !pq_save(no, 0) && !pq_save(no, -1) && !pq_save(no, 1 << 30),
		 "PQ6: SaveParts into no array gave true");
	BX_CHECK(!pq_load(COPY, text) && !pq_load(COPY, 0) && !pq_load(COPY, -1) && !pq_load(COPY, 1 << 30),
		 "PQ6: LoadParts from no array gave true");
	heap_unref(text);
	BX_CHECK(!pq_load(COPY, data) && !parts_try_get(COPY), "PQ6: LoadParts from an array without a page gave true");
	BX_CHECK(pq_save(no, data), "PQ6: SaveParts failed");
	const struct page *good = heap[data].page;
	if (!good || good->nr_vars < 20)
		return;
	const int words = good->nr_vars;
	BX_CHECK(good->values[7].i == pq_sum(good) && good->values[6].i == words, "PQ6: the case's reading of the header is wrong");
	/* a refused save leaves the array as it was */
	BX_CHECK(!pq_save(PQ_MISSING, data) && heap[data].page == good, "PQ6: a refused SaveParts changed the array");
	/* numbers that are no parts' */
	BX_CHECK(!pq_load(0, data) && !pq_load(-5, data) && !pq_load(root, data), "PQ6: LoadParts as 0, -5 or a layer gave true");
	BX_CHECK(parts_is_controller_root(parts_get(root)) && pq_count() == parts, "PQ6: that changed the parts");
	/* data that is not a saved parts */
	pq_refused(alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, 0), COPY, "PQ6 an empty array");
	pq_refused(pq_page(NULL, 40), COPY, "PQ6 forty zeros");
	struct page *image = NULL;
	BX_CHECK(PE_Save(&image) && image, "PQ6: PE_Save failed");
	if (image)
		pq_refused(image, COPY, "PQ6 an engine image");
	for (int i = 0; i < words; i++) {
		struct page *p = pq_page(good, words);
		p->values[i].i ^= 1 << (i % 31);
		pq_refused(p, COPY, "PQ6 one word changed");
	}
	pq_refused(pq_page(good, words + 1), COPY, "PQ6 one word more");
	/* another version, its checksum right (it does not cover the header) */
	struct page *p = pq_page(good, words);
	p->values[5].i++;
	pq_refused(p, COPY, "PQ6 another version");
	/* cut anywhere, with and without a header that says so */
	for (int cut = 0; cut < words; cut++) {
		pq_refused(pq_page(good, cut), COPY, "PQ6 cut");
		if (cut < 8)
			continue;
		p = pq_page(good, cut);
		p->values[6].i = cut;
		p->values[7].i = pq_sum(p);
		pq_refused(p, COPY, "PQ6 cut with a header for it");
	}
	BX_CHECK(pq_count() == parts, "PQ6: %d parts, want %d", pq_count(), parts);
	/* the data itself is good, more than once */
	BX_CHECK(pq_load(COPY, data) && pq_load(COPY + 1, data), "PQ6: LoadParts failed");
	bx_expect(COPY, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ6 the copy");
	bx_expect(COPY + 1, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ6 the second copy");
	/* a number in use is taken over; its child goes back to the layer */
	parts_get(COPY + 2);
	parts_get(COPY + 3);
	lr_set_parent(COPY + 3, COPY + 2);
	PE_SetPos(COPY + 2, 7, 7);
	BX_CHECK(pq_load(COPY + 2, data), "PQ6: LoadParts over a parts failed");
	bx_expect(COPY + 2, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ6 the parts that was loaded over");
	pq_children(COPY + 2, 0, NULL, "PQ6 the parts that was loaded over");
	BX_CHECK(lr_parent(COPY + 3) == root, "PQ6: its child is under %d, want the layer", lr_parent(COPY + 3));
	/* over the template itself */
	BX_CHECK(pq_load(no, data), "PQ6: LoadParts over the template failed");
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ6 the template loaded over itself");
	heap_unref(data);
	PE_UpdateComponent(0);
	printf("PQ6 checked, %d words\n", words);
}

/* --- PQ7 --- */
static void pq_tree(void)
{
	enum { P = 5600, Q, A, B, C, D };
	pq_setup();
	for (int i = P; i <= D; i++)
		parts_get(i);
	const int root = parts_get(P)->controller_no;
	const int top = lr_nchild(root);
	pq_insert(P, 0, A);
	pq_insert(P, 0, B);
	pq_children(P, 2, (int[]){ B, A }, "PQ7 at 0");
	pq_insert(P, 1, C);
	pq_children(P, 3, (int[]){ B, C, A }, "PQ7 at 1");
	pq_insert(P, -4, D);
	pq_children(P, 4, (int[]){ D, B, C, A }, "PQ7 below 0");
	pq_insert(P, 100, D);
	pq_children(P, 4, (int[]){ B, C, A, D }, "PQ7 past the end");
	/* in the same parent the place is counted without the child */
	pq_insert(P, 2, B);
	pq_children(P, 4, (int[]){ C, A, B, D }, "PQ7 forward in the same parent");
	pq_insert(P, 3, B);
	pq_children(P, 4, (int[]){ C, A, D, B }, "PQ7 to the end of the same parent");
	pq_insert(P, 0x7fffffff, C);
	pq_children(P, 4, (int[]){ A, D, B, C }, "PQ7 far past the end");
	/* from another parent */
	pq_insert(Q, 0, D);
	pq_children(P, 3, (int[]){ A, B, C }, "PQ7 the parent it left");
	pq_children(Q, 1, (int[]){ D }, "PQ7 the parent it went to");
	/* nothing of these does anything */
	pq_insert(Q, 0, P);
	pq_children(Q, 2, (int[]){ P, D }, "PQ7 a subtree");
	const int parts = pq_count();
	pq_insert(P, 0, P);
	pq_insert(P, 0, Q);
	pq_insert(A, 0, Q);
	pq_insert(P, 0, PQ_MISSING);
	pq_insert(PQ_MISSING, 0, A);
	pq_insert(P, 0, root);
	pq_insert(0, 0, A);
	pq_insert(P, 0, 0);
	pq_insert(-1, 0, -1);
	pq_clear(PQ_MISSING);
	pq_clear(0);
	pq_clear(-1);
	pq_clear(root);
	pq_clear(D);
	BX_CHECK(pq_count() == parts && !parts_try_get(PQ_MISSING), "PQ7: a refused call made a parts");
	pq_children(P, 3, (int[]){ A, B, C }, "PQ7 after the refused calls");
	pq_children(Q, 2, (int[]){ P, D }, "PQ7 after the refused calls");
	BX_CHECK(lr_parent(Q) == root && !parts_get(root)->parent, "PQ7: a refused call moved the layer or the top");
	PE_UpdateComponent(0);
	/* the children go under the layer, in their order */
	pq_clear(P);
	pq_children(P, 0, NULL, "PQ7 ClearChild");
	const int n = lr_nchild(root);
	BX_CHECK(lr_child(root, n - 3) == A && lr_child(root, n - 2) == B && lr_child(root, n - 1) == C,
		 "PQ7: the layer's last children are %d %d %d", lr_child(root, n - 3), lr_child(root, n - 2), lr_child(root, n - 1));
	pq_clear(Q);
	BX_CHECK(lr_nchild(root) == top, "PQ7: the layer has %d children, want %d", lr_nchild(root), top);
	/* into the layer itself, at a place */
	pq_insert(root, 0, C);
	BX_CHECK(lr_child(root, 0) == C && lr_nchild(root) == top, "PQ7: InsertChild into the layer");
	PE_UpdateComponent(0);
	printf("PQ7 checked\n");
}

/* --- PQ8 --- */
static void pq_image(void)
{
	enum { COPY = 5700, P };
	int no;
	if (!pq_setup_button(&no))
		return;
	parts_get(P);
	BX_CHECK(pq_copy(no, COPY), "PQ8: the copy failed");
	if (!parts_try_get(COPY))
		return;
	bz_set_text(COPY, PQ_NEW);
	PE_SetPos(P, 10, 20);
	PE_SetPos(COPY, 200, 300);
	pq_insert(P, 0, COPY);
	struct bx_btn want = pq_btn;
	want.text = PQ_NEW;
	PE_UpdateComponent(0);
	const int parts = pq_count();
	struct page *saved = NULL;
	BX_CHECK(PE_Save(&saved) && saved, "PQ8: PE_Save failed");
	if (!saved)
		return;
	PE_ReleaseParts(COPY);
	BX_CHECK(PE_Load(&saved), "PQ8: PE_Load failed");
	PE_UpdateComponent(0);
	ca_free_buffer(saved);
	BX_CHECK(pq_count() == parts, "PQ8: %d parts after PE_Load, want %d", pq_count(), parts);
	bx_expect(COPY, &want, BX_N, BX_ON, BX_DOWN, "PQ8 the copy after PE_Load");
	bx_expect(no, &pq_btn, BX_N, BX_ON, BX_DOWN, "PQ8 the template after PE_Load");
	pq_children(P, 1, (int[]){ COPY }, "PQ8 after PE_Load");
	pq_expect_at(COPY, 210, 320, "PQ8 the copy after PE_Load");
	/* and a copy of what was loaded */
	BX_CHECK(pq_copy(COPY, COPY + 5), "PQ8: a copy after PE_Load failed");
	bx_expect(COPY + 5, &want, BX_N, BX_ON, BX_DOWN, "PQ8 a copy after PE_Load");
	printf("PQ8 checked\n");
}

/* --- PQ9 --- */
static void pq_old(void)
{
	enum { P = 5800, A, B, COPY };
	ain->version = 13;
	bx_setup(true);
	parts_get(P);
	parts_get(A);
	parts_get(B);
	PE_SetParentPartsNumber(A, P);
	PE_SetParentPartsNumber(B, P);
	PE_UpdateComponent(0);
	const int parts = pq_count();
	int data = pq_array();
	BX_CHECK(!pq_save(P, data) && !pq_words(data), "PQ9: SaveParts did something");
	BX_CHECK(!pq_load(COPY, data) && !parts_try_get(COPY), "PQ9: LoadParts did something");
	pq_insert(P, 0, B);
	pq_clear(P);
	PE_UpdateComponent(0);
	struct parts *p = parts_get(P);
	BX_CHECK(pq_count() == parts && TAILQ_FIRST(&p->children) == parts_get(A)
		 && TAILQ_NEXT(parts_get(A), child_list_entry) == parts_get(B), "PQ9: the children changed");
	heap_unref(data);
	printf("PQ9 checked\n");
}

static int test_parts_copy(void)
{
	static const struct { const char *name; void (*fn)(void); } cases[] = {
		{ "PQ1", pq_whole }, { "PQ2", pq_own }, { "PQ3", pq_box }, { "PQ4", pq_many }, { "PQ5", pq_values },
		{ "PQ6", pq_refusals }, { "PQ7", pq_tree }, { "PQ8", pq_image }, { "PQ9", pq_old },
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
		printf("PARTS-COPY ENVIRONMENT FAILURE: %d of %d cases could not run, %d failed\n", env, n, failed);
		return 2;
	}
	printf("PARTS-COPY %s: %d of %d cases failed\n", failed ? "FAIL" : "PASS", failed, n);
	return failed ? 1 : 0;
}
