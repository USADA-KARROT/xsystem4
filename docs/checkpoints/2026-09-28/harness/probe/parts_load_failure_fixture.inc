/* parts-load-failure: a parts save (the array PartsEngine.Save writes and
 * Load reads, the parts engine's part of an engine image) that is not one
 * this build writes. Include after controller_id_fixture.inc,
 * parts_image_fixture.inc and forked_cases.inc.
 *
 * Each case runs in its own process (xc_run) with a short time limit, so a
 * load that does not end fails its case. The save is made by the engine
 * itself: three layers (the active one not the top; the upper two without
 * the default ID of their position), a parts on each (plain rectangle
 * states only, so every record has the same words), saved; the
 * cases change words of a copy, or put words in. Each case loads the good
 * save first (the state it leaves, and the save made after it), then makes
 * a parts more, queues a message and takes an activity number, and then
 * loads the bad one through the script's Load. After that the good save
 * must load as it did: the save made then has the same words.
 *
 * What the port does (its own handling; see PE_Load):
 *   Refused  (nothing released) Load is false with a warning naming the
 *            reason, and the layers, the active one, the parts and their
 *            layers, the queued message, the numeral fonts and the activity
 *            numbers are as they were: a version below 0, version 0 (no
 *            layers), a numeral font count past the data, a layer count
 *            below 0 or past 10000, a layer ID section with an ID given twice
 *            or one below the first layer ID, a save that ends after its
 *            mark, a save without the layer fields (an early layout).
 *   Failed   (after the release) Load is false with a warning naming the
 *            reason; there is no parts but the layers' roots, the layers and
 *            the active one are the save's, the message queue is empty, no
 *            numeral font is left and the activity numbers are as they were:
 *            a parts count below 0, far past the data, or one past it; a
 *            state that is not one of the three; a record with a layer's
 *            number; parents in a loop (one, two); a text line count, a
 *            construction operation count and a motion count past the data;
 *            an animation frame count below 0 or past 10000; a hidden list
 *            count below 0 or past the data, a sub colour list count past
 *            the data; a CG deform section, a sound name section (its count,
 *            a length), a unique ID section (below 0, and a count that only
 *            fits with the layer ID section's words), a numeral section (its
 *            count, an entry cut short), a wheel flag section and a speed-up
 *            section whose counts only fit with the layer ID section's
 *            words, an activity section whose length only fits with them,
 *            and a speed-up section with a count below 0 (the activity table
 *            is not replaced); a save without the layer ID section whose
 *            parts count is below 0 (the layers come back with the default
 *            IDs of their positions); parents in a loop through the record
 *            numbered 0; before v14, a parts count below 0 (the layers are
 *            positions, there are no roots; the queue was not measured).
 *   Loads    the good save itself (with no optional section but the empty
 *            activity one); an animation with no frames (comes back with
 *            none and the same words), one whose start number and frame
 *            time are not 0 (comes back with them); 10000 frames (none
 *            found: an empty animation); record numbers 0, -1 and one past
 *            the first layer ID that is no layer; a parent number that names
 *            no parts, a chain of parents and a parent numbered 0; a save
 *            without the layer ID section, a version 7 save, a save of one
 *            controller; a speed-up section after the activity section; an
 *            unknown section before the layer ID section (loads, with a
 *            warning); before v14, a version 0 save of one controller.
 * The checks do not depend on what a sanitizer report says: a case that
 * ends with one ends before it returns, and fails as any other.
 * No game assets or GL are used.
 */

#include <fcntl.h>

#define PLF_LIMIT 10	/* seconds a case may take */
#define PLF_A 7301
#define PLF_B 7302
#define PLF_C 7303
#define PLF_X 7304
#define PLF_PCID 0x44494350
#define PLF_PACT 0x54434150
#define PLF_PCDF 0x46444350
#define PLF_PWHE 0x45485750
#define PLF_PSND 0x444e5350
#define PLF_PUID 0x44495550
#define PLF_PNUM 0x4d554e50
#define PLF_PSPU 0x55505350
#define PLF_HEAD 9	/* "XPE", 0, version, numeral fonts (0), active layer, layers, parts */
#define PLF_STATE 13	/* the words of a plain state */
#define PLF_PENDING (2 + 3 * PLF_STATE + 2 * 18)	/* a record's parent number */

extern void probe_init_parts_table(void);
int probe_activity_parts_no(bool take);

static int plf_layers[3];

/* ---- the save ------------------------------------------------------------- */

/* The second layer is put in below the first one added, so neither of the
 * upper two has the default ID of its position. */
static void plf_scene(void)
{
	ci_setup();
	plf_layers[0] = ci_id_at(0);
	plf_layers[2] = ci_add(-1);
	ci_set_active(plf_layers[0]);
	plf_layers[1] = ci_add(-1);
	if (ci_id_at(1) != plf_layers[1] || ci_id_at(2) != plf_layers[2] || plf_layers[1] == CI_ID(1)
			|| plf_layers[2] == CI_ID(2)) {
		printf("  the layers: %d %d %d\n", ci_id_at(0), ci_id_at(1), ci_id_at(2));
		xc_env_fail("the layers do not have the IDs the scene needs");
	}
	ci_set_active(plf_layers[0]);
	br_box(PLF_A, 10, 20, 100, 50, true);
	ci_set_active(plf_layers[1]);
	br_box(PLF_B, 30, 40, 120, 60, true);
	ci_set_active(plf_layers[2]);
	br_box(PLF_C, 50, 60, 140, 70, true);
	ci_set_active(plf_layers[1]);
}

static struct page *plf_save(void)
{
	struct page *p = NULL;
	if (!PE_Save(&p))
		return NULL;
	return p;
}

static bool plf_same_words(struct page *a, struct page *b)
{
	if (!a || !b || a->nr_vars != b->nr_vars)
		return false;
	for (int i = 0; i < a->nr_vars; i++)
		if (a->values[i].i != b->values[i].i)
			return false;
	return true;
}

/* A page of n words, the first m of them p's. */
static struct page *plf_page(struct page *p, int n)
{
	union vm_value dim = { .i = n };
	struct page *q = alloc_array(1, &dim, AIN_ARRAY_INT, 0, false);
	for (int i = 0; i < n && p && i < p->nr_vars; i++)
		q->values[i].i = p->values[i].i;
	return q;
}

/* p with the n words w put in at pos. */
static struct page *plf_insert(struct page *p, int pos, const int *w, int n)
{
	struct page *q = plf_page(NULL, p->nr_vars + n);
	for (int i = 0; i < pos; i++)
		q->values[i].i = p->values[i].i;
	for (int i = 0; i < n; i++)
		q->values[pos + i].i = w[i];
	for (int i = pos; i < p->nr_vars; i++)
		q->values[i + n].i = p->values[i].i;
	return q;
}

/* p without the n words at pos. */
static struct page *plf_remove(struct page *p, int pos, int n)
{
	struct page *q = plf_page(NULL, p->nr_vars - n);
	for (int i = 0, k = 0; i < p->nr_vars; i++)
		if (i < pos || i >= pos + n)
			q->values[k++].i = p->values[i].i;
	return q;
}

/* Where things are in a save of plf_scene (plf_layout checks it). */
static int plf_record(struct page *p, int no)
{
	for (int i = PLF_HEAD; p && i + 1 < p->nr_vars; i++)
		if (p->values[i].i == no && p->values[i + 1].i >= 0 && p->values[i + 1].i <= 2)
			return i;
	return -1;
}
static int plf_pcid(struct page *p) { return p->nr_vars - 6; }
static int plf_pact(struct page *p) { return plf_pcid(p) - 6; }
static int plf_hidden(struct page *p) { return plf_pact(p) - 2; }

static bool plf_layout(struct page *p)
{
	if (!p || p->nr_vars < PLF_HEAD + 20)
		return false;
	int a = plf_record(p, PLF_A), b = plf_record(p, PLF_B), c = plf_record(p, PLF_C);
	int size = b - a, h = plf_hidden(p);
	bool ok = p->values[4].i == 14 && p->values[5].i == 0 && p->values[7].i == 3 && p->values[8].i == 3
		&& a == PLF_HEAD && c - b == size && h - c == size && p->values[h].i == 0 && p->values[h + 1].i == 0
		&& p->values[plf_pact(p)].i == PLF_PACT && p->values[plf_pcid(p)].i == PLF_PCID
		&& p->values[plf_pcid(p) + 1].i == 3;
	for (int r = a; ok && r <= c; r += size)
		ok = p->values[r + PLF_PENDING].i == -1 && p->values[r + size - 1].i == 0;
	if (!ok)
		printf("  the save's layout: %d words, version %d, fonts %d, layers %d, parts %d, records at %d %d %d, "
		       "hidden list at %d\n", p->nr_vars, p->values[4].i, p->values[5].i, p->values[7].i, p->values[8].i,
		       a, b, c, h);
	return ok;
}

/* ---- the load and the state it leaves ------------------------------------- */

static char plf_err[8192];
static bool plf_engine_load;	/* PE_Load itself (an engine before v14), not the script's Load */

/* The script's Load of a copy of p; stderr in plf_err (a pipe, read after the
 * load returned; what a load that does not return writes is lost with it). */
static bool plf_load(struct page *p)
{
	int fd[2];
	plf_err[0] = 0;
	if (pipe(fd))
		xc_env_fail("no pipe");
	fcntl(fd[1], F_SETFL, O_NONBLOCK);
	fflush(stderr);
	int saved = dup(2);
	dup2(fd[1], 2);
	close(fd[1]);
	int slot = heap_alloc_slot(VM_PAGE);
	heap_set_page(slot, p ? copy_page(p) : NULL);
	heap_ref(slot);
	struct page *direct = heap[slot].page;
	bool ok = plf_engine_load ? PE_Load(&direct) : pi_load(slot);
	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	fcntl(fd[0], F_SETFL, O_NONBLOCK);
	ssize_t n = read(fd[0], plf_err, sizeof plf_err - 1);
	plf_err[n > 0 ? n : 0] = 0;
	close(fd[0]);
	for (char *line = plf_err; *line;) {
		char *nl = strchr(line, '\n');
		int len = nl ? (int)(nl - line) : (int)strlen(line);
		printf("    | %.*s\n", len > 200 ? 200 : len, line);
		if (!nl)
			break;
		line = nl + 1;
	}
	return ok;
}

struct plf_state {
	int nr, ids[8], active, roots;
	int parts, nos[8], owners[8];
	int msgs, fonts, next;
};

static void plf_take(struct plf_state *s)
{
	memset(s, 0, sizeof *s);
	s->nr = ctrl_stack.nr_controllers;
	for (int i = 0; i < s->nr && i < 8; i++) {
		s->ids[i] = ctrl_stack.ids[i];
		struct parts *root = parts_try_get(ctrl_stack.ids[i]);
		s->roots += root && parts_is_controller_root(root);
	}
	s->active = ctrl_stack.active;
	struct parts *p;
	PARTS_LIST_FOREACH(p) {
		if (parts_is_controller_root(p))
			continue;
		if (s->parts < 8) {
			s->nos[s->parts] = p->no;
			s->owners[s->parts] = p->controller_no;
		}
		s->parts++;
	}
	s->msgs = br_msg_type_raw() == -1 ? 0 : 1;
	s->fonts = parts_nr_numeral_fonts;
	s->next = probe_activity_parts_no(false);
}

static bool plf_same_state(const struct plf_state *a, const struct plf_state *b)
{
	return !memcmp(a, b, sizeof *a);
}

static void plf_print(const char *what, const struct plf_state *s)
{
	printf("  %s: %d layers [%d %d %d %d] active %d roots %d; %d parts [%d/%d %d/%d %d/%d %d/%d]; "
	       "messages %d fonts %d next activity number %d\n", what, s->nr, s->ids[0], s->ids[1], s->ids[2], s->ids[3],
	       s->active, s->roots, s->parts, s->nos[0], s->owners[0], s->nos[1], s->owners[1], s->nos[2],
	       s->owners[2], s->nos[3], s->owners[3], s->msgs, s->fonts, s->next);
}

/* ---- the runner ------------------------------------------------------------ */

enum plf_kind { PLF_REFUSED, PLF_FAILED };

static struct page *plf_good, *plf_direct;
static struct plf_state plf_want;

/* The scene, its save, the load of it and the save after; then the things
 * the bad load must leave alone or take away. */
static bool plf_prepare(void)
{
	plf_scene();
	plf_good = plf_save();
	XC_CHECK(plf_layout(plf_good), "the save does not have the layout the cases change");
	XC_CHECK(plf_load(plf_good), "the good save does not load");
	plf_take(&plf_want);
	plf_direct = plf_save();
	XC_CHECK(plf_want.nr == 3 && plf_want.parts == 3 && plf_want.roots == 3, "the good save's state");
	ci_set_active(plf_layers[0]);
	br_box(PLF_X, 0, 0, 10, 10, true);
	ci_set_active(plf_layers[2]);
	parts_enqueue_message(2, PLF_A, 5, 9001);
	probe_activity_parts_no(true);
	probe_activity_parts_no(true);
	return plf_good && plf_direct && !xc_failures;
}

/* After the case: the good save loads as it did. */
static void plf_again(void)
{
	XC_CHECK(plf_load(plf_good), "the good save does not load after the case");
	struct page *again = plf_save();
	XC_CHECK(plf_same_words(again, plf_direct), "the save after loading the good save again has other words "
		 "(%d words, %d before)", again ? again->nr_vars : -1, plf_direct ? plf_direct->nr_vars : -1);
	struct plf_state s;
	plf_take(&s);
	XC_CHECK(s.nr == plf_want.nr && !memcmp(s.ids, plf_want.ids, sizeof s.ids) && s.active == plf_want.active
		 && s.parts == plf_want.parts && !memcmp(s.nos, plf_want.nos, sizeof s.nos)
		 && !memcmp(s.owners, plf_want.owners, sizeof s.owners),
		 "the state after loading the good save again is another");
}

/* After a load that failed: the layers, the active one and the roots of
 * want, no parts, no numeral font; msgs: the queued messages want has (v14:
 * none; before v14 they are not touched); the activity numbers as before. */
static void plf_check_failed(const struct plf_state *want, const struct plf_state *before,
		const struct plf_state *got, int msgs)
{
	bool layers = got->nr == want->nr && !memcmp(got->ids, want->ids, sizeof got->ids)
		&& got->active == want->active && got->roots == want->roots;
	XC_CHECK(layers, "the layers are not the save's");
	XC_CHECK(got->parts == 0, "%d parts are left", got->parts);
	XC_CHECK(got->msgs == msgs, "%d messages queued, want %d", got->msgs, msgs);
	XC_CHECK(got->fonts == 0, "%d numeral fonts are left", got->fonts);
	XC_CHECK(got->next == before->next, "the activity numbers were replaced (next %d, was %d)", got->next,
		 before->next);
	if (!layers || got->parts || got->msgs != msgs || got->fonts || got->next != before->next) {
		plf_print("want", want);
		plf_print("got", got);
	}
}

/* Load bad after the scene's good save; kind: what it must do; want: the
 * layers a failed load leaves. */
static void plf_run_want(enum plf_kind kind, struct page *bad, const char *reason, const struct plf_state *want)
{
	struct plf_state before, got;
	plf_take(&before);
	xc_ready();
	bool ok = plf_load(bad);
	plf_take(&got);
	XC_CHECK(!ok, "Load returned true");
	XC_CHECK(strstr(plf_err, "not loaded") && strstr(plf_err, reason), "no warning saying \"%s\"", reason);
	if (kind == PLF_REFUSED) {
		XC_CHECK(plf_same_state(&before, &got), "the load changed the state");
		XC_CHECK(parts_try_get(PLF_X) != NULL, "a parts made before the load is gone");
		if (!plf_same_state(&before, &got)) {
			plf_print("before", &before);
			plf_print("after", &got);
		}
	} else {
		plf_check_failed(want, &before, &got, 0);
	}
	plf_again();
}

static void plf_run(enum plf_kind kind, struct page *(*make)(struct page *), const char *reason)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	plf_run_want(kind, make(plf_good), reason, &plf_want);
}

#define PLF_SET(p, pos, v) do { if ((pos) >= 0 && (pos) < (p)->nr_vars) (p)->values[pos].i = (v); } while (0)

/* ---- refused ---------------------------------------------------------------- */

static struct page *plf_m_version_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 4, -1); return p; }
static struct page *plf_m_version0(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 4, 0); return p; }
static struct page *plf_m_fonts_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 5, -1); return p; }
static struct page *plf_m_fonts_over(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, 5, (p->nr_vars - 6) / 14 + 1);
	return p;
}
static struct page *plf_m_layers_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 7, -1); return p; }
static struct page *plf_m_layers_over(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 7, 10001); return p; }
static struct page *plf_m_id_twice(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_pcid(p) + 3, p->values[plf_pcid(p) + 2].i);
	return p;
}
static struct page *plf_m_id_low(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, plf_pcid(p) + 3, 5); return p; }
static struct page *plf_m_mark_only(struct page *g) { return plf_page(g, 4); }
static struct page *plf_m_early(struct page *g)
{
	struct page *p = plf_remove(g, 6, 2);
	PLF_SET(p, 7, 1000001000);	/* the first record's number, read as the layer count */
	return p;
}

static void plf_r1(void) { plf_run(PLF_REFUSED, plf_m_version_neg, "no valid version"); }
static void plf_r2(void) { plf_run(PLF_REFUSED, plf_m_version0, "version 0"); }
static void plf_r3(void) { plf_run(PLF_REFUSED, plf_m_fonts_neg, "numeral font count"); }
static void plf_r4(void) { plf_run(PLF_REFUSED, plf_m_fonts_over, "numeral font count"); }
static void plf_r5(void) { plf_run(PLF_REFUSED, plf_m_layers_neg, "layer count"); }
static void plf_r6(void) { plf_run(PLF_REFUSED, plf_m_layers_over, "layer count"); }
static void plf_r7(void) { plf_run(PLF_REFUSED, plf_m_id_twice, "layer ID section"); }
static void plf_r8(void) { plf_run(PLF_REFUSED, plf_m_id_low, "layer ID section"); }
static void plf_r9(void) { plf_run(PLF_REFUSED, plf_m_mark_only, "no valid version"); }
static void plf_r10(void) { plf_run(PLF_REFUSED, plf_m_early, "layer count"); }

/* ---- failed ----------------------------------------------------------------- */

static int plf_size(struct page *p) { return plf_record(p, PLF_B) - plf_record(p, PLF_A); }
static int plf_body(struct page *p) { return plf_pcid(p); }	/* the words before the layer ID section */

static struct page *plf_m_parts_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 8, -1); return p; }
static struct page *plf_m_parts_far(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 8, 0x7fffffff); return p; }
static struct page *plf_m_parts_one(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, 8, 4); return p; }
static struct page *plf_m_state3(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, plf_record(p, PLF_B) + 1, 3); return p; }
static struct page *plf_m_state_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, plf_record(p, PLF_B) + 1, -1); return p; }
static struct page *plf_m_root(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_record(p, PLF_B), plf_layers[1]);
	return p;
}
static struct page *plf_m_loop1(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_record(p, PLF_B) + PLF_PENDING, PLF_B);
	return p;
}
static struct page *plf_m_loop2(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_record(p, PLF_B) + PLF_PENDING, PLF_C);
	PLF_SET(p, plf_record(p, PLF_C) + PLF_PENDING, PLF_B);
	return p;
}
/* B's first state made a text (its style and 太さ 0) with a line count one
 * past the data. */
static struct page *plf_m_lines(struct page *g)
{
	int at = plf_record(g, PLF_B) + 2;
	int w[22] = { 0 };
	struct page *p = plf_insert(g, at + PLF_STATE, w, 22);
	PLF_SET(p, at, PARTS_TEXT);
	int after = at + PLF_STATE + 22;
	PLF_SET(p, after - 1, plf_body(p) - after + 1);
	return p;
}
static struct page *plf_m_ops(struct page *g)
{
	int at = plf_record(g, PLF_B) + 2;
	int w[1] = { 0 };
	struct page *p = plf_insert(g, at + PLF_STATE, w, 1);
	PLF_SET(p, at, PARTS_CONSTRUCTION_PROCESS);
	int after = at + PLF_STATE + 1;
	PLF_SET(p, after - 1, plf_body(p) - after + 1);
	return p;
}
static struct page *plf_m_motions(struct page *g)
{
	struct page *p = copy_page(g);
	int at = plf_record(p, PLF_B) + plf_size(p) - 1;
	PLF_SET(p, at, plf_body(p) - (at + 1) + 1);
	return p;
}
/* B's first state made an animation with no name, n frames, the start
 * number start and the frame time time. */
static struct page *plf_anim_at(struct page *g, int start, int n, int time)
{
	int at = plf_record(g, PLF_B) + 2;
	int w[6] = { 0, start, n, time, 0, 0 };	/* no name, start, frames, time, elapsed, frame */
	struct page *p = plf_insert(g, at + PLF_STATE, w, 6);
	PLF_SET(p, at, PARTS_ANIMATION);
	return p;
}
static struct page *plf_anim(struct page *g, int n) { return plf_anim_at(g, 0, n, 0); }
static struct page *plf_m_frames_neg(struct page *g) { return plf_anim(g, -1); }
static struct page *plf_m_frames_over(struct page *g) { return plf_anim(g, 10001); }
static struct page *plf_m_hidden_neg(struct page *g) { struct page *p = copy_page(g); PLF_SET(p, plf_hidden(p), -1); return p; }
static struct page *plf_m_hidden_over(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_hidden(p), plf_body(p) - plf_hidden(p));
	return p;
}
static struct page *plf_m_sub_over(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_hidden(p) + 1, plf_body(p) - plf_hidden(p));
	return p;
}
/* Words put in before the activity section (where the optional sections
 * the case names come). */
static struct page *plf_before_pact(struct page *g, const int *w, int n) { return plf_insert(g, plf_pact(g), w, n); }
static struct page *plf_m_deform_neg(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PCDF, -1 }, 2); }
static struct page *plf_m_deform_over(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PCDF, 1000 }, 2); }
static struct page *plf_m_sound_over(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PSND, 1000000 }, 2); }
static struct page *plf_m_sound_len(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PSND, 1, PLF_A, 1000000 }, 4); }
static struct page *plf_m_uid_neg(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PUID, -1 }, 2); }
/* A count that fits only with the activity and layer ID sections' words. */
static struct page *plf_tail_count(struct page *g, int mark, int at, int per)
{
	struct page *p = plf_insert(g, at, (int[]){ mark, 0 }, 2);
	PLF_SET(p, at + 1, (p->nr_vars - (at + 2)) / per);
	return p;
}
static struct page *plf_m_uid_tail(struct page *g) { return plf_tail_count(g, PLF_PUID, plf_pact(g), 2); }
static struct page *plf_m_wheel_tail(struct page *g) { return plf_tail_count(g, PLF_PWHE, plf_pact(g), 1); }
static struct page *plf_m_speed_tail(struct page *g) { return plf_tail_count(g, PLF_PSPU, plf_pcid(g), 1); }
static struct page *plf_m_numeral_over(struct page *g) { return plf_before_pact(g, (int[]){ PLF_PNUM, 1000000 }, 2); }
static struct page *plf_m_numeral_cut(struct page *g)
{
	return plf_before_pact(g, (int[]){ PLF_PNUM, 1, PLF_A, 0, 0, 0, 0, 0 }, 8);
}
static struct page *plf_m_activity_tail(struct page *g)
{
	struct page *p = copy_page(g);
	PLF_SET(p, plf_pact(p) + 1, p->nr_vars - (plf_pact(p) + 2));
	return p;
}
static struct page *plf_m_speed_neg(struct page *g) { return plf_insert(g, plf_pcid(g), (int[]){ PLF_PSPU, -1 }, 2); }

static void plf_f1(void) { plf_run(PLF_FAILED, plf_m_parts_neg, "parts count"); }
static void plf_f2(void) { plf_run(PLF_FAILED, plf_m_parts_far, "parts count"); }
static void plf_f3(void) { plf_run(PLF_FAILED, plf_m_parts_one, "parts record"); }
static void plf_f4(void) { plf_run(PLF_FAILED, plf_m_state3, "state is not one"); }
static void plf_f5(void) { plf_run(PLF_FAILED, plf_m_state_neg, "state is not one"); }
static void plf_f6(void) { plf_run(PLF_FAILED, plf_m_root, "number of a layer"); }
static void plf_f7(void) { plf_run(PLF_FAILED, plf_m_loop1, "parents in a loop"); }
static void plf_f8(void) { plf_run(PLF_FAILED, plf_m_loop2, "parents in a loop"); }
static void plf_f9(void) { plf_run(PLF_FAILED, plf_m_lines, "count it cannot have"); }
static void plf_f10(void) { plf_run(PLF_FAILED, plf_m_ops, "count it cannot have"); }
static void plf_f11(void) { plf_run(PLF_FAILED, plf_m_motions, "motion count"); }
static void plf_f12(void) { plf_run(PLF_FAILED, plf_m_frames_neg, "count it cannot have"); }
static void plf_f13(void) { plf_run(PLF_FAILED, plf_m_frames_over, "count it cannot have"); }
static void plf_f14(void) { plf_run(PLF_FAILED, plf_m_hidden_neg, "hidden parts list"); }
static void plf_f15(void) { plf_run(PLF_FAILED, plf_m_hidden_over, "hidden parts list"); }
static void plf_f16(void) { plf_run(PLF_FAILED, plf_m_sub_over, "sub colour parts list"); }
static void plf_f17(void) { plf_run(PLF_FAILED, plf_m_deform_neg, "CG deform section"); }
static void plf_f18(void) { plf_run(PLF_FAILED, plf_m_deform_over, "CG deform section"); }
static void plf_f19(void) { plf_run(PLF_FAILED, plf_m_sound_over, "sound name section"); }
static void plf_f20(void) { plf_run(PLF_FAILED, plf_m_sound_len, "sound name section"); }
static void plf_f21(void) { plf_run(PLF_FAILED, plf_m_uid_neg, "unique ID section"); }
static void plf_f22(void) { plf_run(PLF_FAILED, plf_m_uid_tail, "unique ID section"); }
static void plf_f23(void) { plf_run(PLF_FAILED, plf_m_wheel_tail, "wheel flag section"); }
static void plf_f24(void) { plf_run(PLF_FAILED, plf_m_numeral_over, "numeral section"); }
static void plf_f25(void) { plf_run(PLF_FAILED, plf_m_numeral_cut, "numeral section"); }
static void plf_f26(void) { plf_run(PLF_FAILED, plf_m_activity_tail, "activity section"); }
static void plf_f27(void) { plf_run(PLF_FAILED, plf_m_speed_tail, "speed-up section"); }
static void plf_f28(void) { plf_run(PLF_FAILED, plf_m_speed_neg, "speed-up section"); }

/* A save without the layer ID section (an earlier writer) that fails after
 * the release: its layers come back with the default IDs of their
 * positions, and the active one is the one at the save's active position. */
static void plf_f29(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *bad = plf_page(plf_good, plf_good->nr_vars - 6);
	PLF_SET(bad, 8, -1);
	struct plf_state want = plf_want;
	for (int i = 0; i < 3; i++)
		want.ids[i] = CI_ID(i);
	want.active = CI_ID(1);
	plf_run_want(PLF_FAILED, bad, "parts count", &want);
}

/* Parents in a loop through the record numbered 0 (a number saves have). */
static struct page *plf_m_loop0(struct page *g)
{
	struct page *p = copy_page(g);
	int a = plf_record(p, PLF_A), b = plf_record(p, PLF_B);
	PLF_SET(p, a, 0);
	PLF_SET(p, a + PLF_PENDING, PLF_B);
	PLF_SET(p, b + PLF_PENDING, 0);
	return p;
}
static void plf_f30(void) { plf_run(PLF_FAILED, plf_m_loop0, "parents in a loop"); }

/* An engine before v14 (its layer IDs are positions, there are no roots and
 * no message queue of the load's, and its saves are version 3): three
 * layers pushed, the second active, a parts on each; or one controller with
 * two parts. The engine's PE_Load is called (the script's Load of such a
 * game has another argument). */
static struct page *plf_v13_scene(bool multi)
{
	ci_setup();
	ain->version = 13;
	parts_multi_controller = multi;
	probe_init_parts_table();
	plf_engine_load = true;
	br_box(PLF_A, 10, 20, 100, 50, true);
	if (multi)
		PE_AddController(-1);
	br_box(PLF_B, 30, 40, 120, 60, true);
	if (multi) {
		PE_AddController(-1);
		br_box(PLF_C, 50, 60, 140, 70, true);
		PE_set_active_controller(1);
	}
	struct page *p = plf_save();
	if (!p || p->nr_vars < PLF_HEAD || p->values[4].i != 3)
		xc_env_fail("no version 3 save");
	return p;
}

/* Before v14, a save that fails after the release: its layers come back as
 * it has them, the active one too; no parts are left. */
static void plf_f31(void)
{
	struct page *good = plf_v13_scene(true);
	if (good->values[6].i != 1 || good->values[7].i != 3 || good->values[8].i != 3)
		xc_env_fail("the version 3 save's header");
	XC_CHECK(plf_load(good), "the good version 3 save does not load");
	struct plf_state want, before, got;
	plf_take(&want);
	XC_CHECK(want.nr == 3 && want.ids[0] == 0 && want.ids[1] == 1 && want.ids[2] == 2 && want.active == 1
		 && want.roots == 0 && want.parts == 3, "the good version 3 save's state");
	PE_set_active_controller(2);
	br_box(PLF_X, 0, 0, 10, 10, true);
	struct page *bad = copy_page(good);
	PLF_SET(bad, 8, -1);
	plf_take(&before);
	xc_ready();
	bool ok = plf_load(bad);
	plf_take(&got);
	XC_CHECK(!ok, "Load returned true");
	XC_CHECK(strstr(plf_err, "not loaded") && strstr(plf_err, "parts count"), "no warning saying \"parts count\"");
	plf_check_failed(&want, &before, &got, before.msgs);
	XC_CHECK(plf_load(good) && parts_try_get(PLF_C) && ctrl_stack.active == 1,
		 "the good version 3 save does not load after the case");
}

/* ---- loads ------------------------------------------------------------------- */

/* Load p (after the good save's load), expect true and no "not loaded"
 * warning; warn: a word the warnings must have, or NULL. */
static bool plf_loads(struct page *p, const char *warn)
{
	xc_ready();
	bool ok = plf_load(p);
	XC_CHECK(ok, "Load returned false");
	XC_CHECK(!strstr(plf_err, "not loaded"), "a warning says the save was not loaded");
	if (warn)
		XC_CHECK(strstr(plf_err, warn), "no warning saying \"%s\"", warn);
	return ok;
}

static void plf_l1(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	plf_loads(plf_good, NULL);
	struct plf_state s;
	plf_take(&s);
	XC_CHECK(s.nr == plf_want.nr && !memcmp(s.ids, plf_want.ids, sizeof s.ids) && s.active == plf_want.active
		 && s.parts == 3 && !parts_try_get(PLF_X) && s.msgs == 0, "the good save's state did not come back");
	XC_CHECK(strstr(plf_err, "words after") == NULL, "a warning about words after the sections");
	plf_again();
}

/* An animation with no frames, as the script's setter of its surface area
 * leaves one: it comes back with none, and its save has the same words. */
static void plf_l2(void)
{
	plf_scene();
	PE_SetLoopCGSurfaceArea(PLF_B, 1, 2, 3, 4, 1);
	struct parts *b = parts_try_get(PLF_B);
	if (!b || b->states[0].type != PARTS_ANIMATION || b->states[0].anim.nr_frames)
		xc_env_fail("no animation without frames");
	struct page *saved = plf_save();
	plf_loads(saved, NULL);
	b = parts_try_get(PLF_B);
	XC_CHECK(b && b->states[0].type == PARTS_ANIMATION && b->states[0].anim.nr_frames == 0
		 && b->states[0].anim.frames == NULL, "the animation did not come back without frames");
	struct page *again = plf_save();
	XC_CHECK(plf_same_words(saved, again), "the save after the load has other words");
	PE_UpdateComponent(16);
	XC_CHECK(parts_try_get(PLF_B) != NULL, "the parts went in an update");
}

/* 10000 frames that are not found: an empty animation, as before. */
static void plf_l3(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	plf_loads(plf_anim(plf_good, 10000), NULL);
	struct parts *b = parts_try_get(PLF_B);
	XC_CHECK(b && b->states[0].type == PARTS_ANIMATION && b->states[0].anim.nr_frames == 0, "the animation");
	plf_again();
}

/* Record numbers 0 and -1 (saves have such records) and a number past the
 * first layer ID that is no layer: loaded as any other. */
static void plf_l5(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *p = copy_page(plf_good);
	PLF_SET(p, plf_record(p, PLF_A), 0);
	PLF_SET(p, plf_record(p, PLF_B), -1);
	PLF_SET(p, plf_record(p, PLF_C), 1000001499);
	plf_loads(p, NULL);
	XC_CHECK(parts_try_get(0) && parts_try_get(-1) && parts_try_get(1000001499), "the records were not loaded");
	plf_again();
}

/* A parent number that names no parts (left as it is) and a chain of
 * parents C under B under A. */
static void plf_l6(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *p = copy_page(plf_good);
	PLF_SET(p, plf_record(p, PLF_A) + PLF_PENDING, 7999);
	PLF_SET(p, plf_record(p, PLF_B) + PLF_PENDING, PLF_A);
	PLF_SET(p, plf_record(p, PLF_C) + PLF_PENDING, PLF_B);
	plf_loads(p, NULL);
	struct parts *a = parts_try_get(PLF_A), *b = parts_try_get(PLF_B), *c = parts_try_get(PLF_C);
	XC_CHECK(a && b && c && b->parent == a && c->parent == b && a->parent && parts_is_controller_root(a->parent),
		 "the parents: B under %d, C under %d, A under %d", b && b->parent ? b->parent->no : -1,
		 c && c->parent ? c->parent->no : -1, a && a->parent ? a->parent->no : -1);
	plf_again();
}

/* A save without the layer ID section (an earlier writer) and a version 7
 * save: they load as before. */
static void plf_l7(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *old = plf_page(plf_good, plf_good->nr_vars - 6);
	plf_loads(old, "without controller IDs");
	XC_CHECK(ctrl_stack.nr_controllers == 3 && parts_try_get(PLF_C), "the save without the section");
	struct page *v7 = copy_page(plf_good);
	int cut = ci_to_v7(v7, 3);
	XC_CHECK(cut > 0, "no version 7 save");
	bool ok = plf_load(v7);
	XC_CHECK(ok && !strstr(plf_err, "not loaded"), "the version 7 save did not load");
	XC_CHECK(ctrl_stack.nr_controllers == 3 && ctrl_stack.ids[1] == plf_layers[1] && parts_try_get(PLF_C),
		 "the version 7 save's layers");
	v7->nr_vars += cut;
	plf_again();
}

/* A save of one controller (no layer fields, no ID section). */
static void plf_l8(void)
{
	ci_setup();
	parts_multi_controller = false;
	br_box(PLF_A, 10, 20, 100, 50, true);
	br_box(PLF_B, 30, 40, 120, 60, true);
	struct page *saved = plf_save();
	br_box(PLF_X, 0, 0, 10, 10, true);
	plf_loads(saved, NULL);
	XC_CHECK(parts_try_get(PLF_A) && parts_try_get(PLF_B) && !parts_try_get(PLF_X), "the save of one controller");
	struct page *again = plf_save();
	XC_CHECK(plf_same_words(saved, again), "the save after the load has other words");
}

/* A speed-up section after the activity section: read before the activity
 * table is replaced, applied after. */
static void plf_l9(void)
{
	plf_scene();
	parts_try_get(PLF_B)->speed_up_disabled = true;
	struct page *saved = plf_save();
	XC_CHECK(saved && saved->values[saved->nr_vars - 6 - 3].i == PLF_PSPU, "no speed-up section before the layer IDs");
	parts_try_get(PLF_B)->speed_up_disabled = false;
	plf_loads(saved, NULL);
	struct parts *b = parts_try_get(PLF_B), *a = parts_try_get(PLF_A);
	XC_CHECK(b && b->speed_up_disabled && a && !a->speed_up_disabled, "the speed-up flags did not come back");
}

/* A section this build does not know, before the layer ID section: loaded,
 * the words are left with a warning. */
static void plf_l10(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	plf_loads(plf_insert(plf_good, plf_pcid(plf_good), (int[]){ 0x5a5a5a5a, 1, 2 }, 3), "words after");
	XC_CHECK(ctrl_stack.nr_controllers == 3 && ctrl_stack.ids[2] == plf_layers[2] && parts_try_get(PLF_C),
		 "the save's layers and parts");
	plf_again();
}

/* An animation with no frames whose start number and frame time are not 0:
 * it comes back with none and those two, and its save has the same words. */
static void plf_l11(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *p = plf_anim_at(plf_direct, 5, 0, 33);
	plf_loads(p, NULL);
	struct parts *b = parts_try_get(PLF_B);
	XC_CHECK(b && b->states[0].type == PARTS_ANIMATION && b->states[0].anim.nr_frames == 0
		 && b->states[0].anim.frames == NULL && b->states[0].anim.start_no == 5
		 && b->states[0].anim.frame_time == 33, "the animation: start %d, time %d, %d frames, want 5 33 0",
		 b ? b->states[0].anim.start_no : -1, b ? b->states[0].anim.frame_time : -1,
		 b ? (int)b->states[0].anim.nr_frames : -1);
	struct page *again = plf_save();
	XC_CHECK(plf_same_words(p, again), "the save after the load has other words");
	plf_again();
}

/* A parent numbered 0 and no loop: the child hangs under the parts 0. */
static void plf_l12(void)
{
	if (!plf_prepare())
		xc_env_fail("the scene could not be made");
	struct page *p = copy_page(plf_good);
	int a = plf_record(p, PLF_A), b = plf_record(p, PLF_B);
	PLF_SET(p, a, 0);
	PLF_SET(p, b + PLF_PENDING, 0);
	plf_loads(p, NULL);
	struct parts *zero = parts_try_get(0), *child = parts_try_get(PLF_B);
	XC_CHECK(zero && child && child->parent == zero, "B hangs under %d, want 0",
		 child && child->parent ? child->parent->no : -1);
	plf_again();
}

/* Before v14, one controller: a version 0 save (made from a version 3 one:
 * no numeral font count, no message window and alpha clipper numbers) is
 * read as it was. */
static void plf_l13(void)
{
	/* "XPE", the version, the font count (0), the parts count, two records
	 * of a plain state each, ending in their motion count (0) */
	struct page *v3 = plf_v13_scene(false);
	int size = (v3->nr_vars - 7) / 2;
	bool layout = v3->values[5].i == 0 && v3->values[6].i == 2 && (v3->nr_vars - 7) % 2 == 0
		&& v3->values[7].i == PLF_A && v3->values[7 + size].i == PLF_B && v3->values[7 + size - 1].i == 0
		&& v3->values[v3->nr_vars - 1].i == 0 && size == PLF_PENDING + 10 + 2 + 1;
	if (!layout) {
		printf("  the version 3 save: %d words, fonts %d, parts %d, records of %d words\n", v3->nr_vars,
		       v3->values[5].i, v3->values[6].i, size);
		xc_env_fail("the version 3 save does not have the layout the case changes");
	}
	/* the two words after a record's draw filter, the second record's first */
	struct page *t1 = plf_remove(v3, 7 + size + PLF_PENDING + 10, 2);
	struct page *t2 = plf_remove(t1, 7 + PLF_PENDING + 10, 2);
	struct page *v0 = plf_remove(t2, 5, 1);
	PLF_SET(v0, 4, 0);
	br_box(PLF_X, 0, 0, 10, 10, true);
	plf_loads(v0, NULL);
	struct parts *a = parts_try_get(PLF_A), *b = parts_try_get(PLF_B);
	XC_CHECK(a && b && !parts_try_get(PLF_X) && a->local.pos.x == 10 && a->local.pos.y == 20
		 && b->local.pos.x == 30 && b->local.pos.y == 40 && a->clickable && b->clickable,
		 "the version 0 save's parts: A %s at %d %d, B %s at %d %d, X %s", a ? "there" : "missing",
		 a ? a->local.pos.x : 0, a ? a->local.pos.y : 0, b ? "there" : "missing", b ? b->local.pos.x : 0,
		 b ? b->local.pos.y : 0, parts_try_get(PLF_X) ? "left" : "gone");
}

static int test_parts_load_failure(void)
{
	static const struct xc_case cases[] = {
		{ "PLF-R1 version below 0", plf_r1 },
		{ "PLF-R2 version 0", plf_r2 },
		{ "PLF-R3 numeral font count below 0", plf_r3 },
		{ "PLF-R4 numeral font count past the data", plf_r4 },
		{ "PLF-R5 layer count below 0", plf_r5 },
		{ "PLF-R6 layer count 10001", plf_r6 },
		{ "PLF-R7 layer ID given twice", plf_r7 },
		{ "PLF-R8 layer ID below the first", plf_r8 },
		{ "PLF-R9 the mark only", plf_r9 },
		{ "PLF-R10 no layer fields", plf_r10 },
		{ "PLF-F1 parts count below 0", plf_f1 },
		{ "PLF-F2 parts count far past the data", plf_f2 },
		{ "PLF-F3 parts count one more", plf_f3 },
		{ "PLF-F4 state 3", plf_f4 },
		{ "PLF-F5 state below 0", plf_f5 },
		{ "PLF-F6 record with a layer's number", plf_f6 },
		{ "PLF-F7 parent of its own", plf_f7 },
		{ "PLF-F8 two parents of each other", plf_f8 },
		{ "PLF-F9 text line count past the data", plf_f9 },
		{ "PLF-F10 construction count past the data", plf_f10 },
		{ "PLF-F11 motion count past the data", plf_f11 },
		{ "PLF-F12 frame count below 0", plf_f12 },
		{ "PLF-F13 frame count 10001", plf_f13 },
		{ "PLF-F14 hidden list count below 0", plf_f14 },
		{ "PLF-F15 hidden list count past the data", plf_f15 },
		{ "PLF-F16 sub colour list count past the data", plf_f16 },
		{ "PLF-F17 CG deform count below 0", plf_f17 },
		{ "PLF-F18 CG deform count past the data", plf_f18 },
		{ "PLF-F19 sound name count past the data", plf_f19 },
		{ "PLF-F20 sound name length past the data", plf_f20 },
		{ "PLF-F21 unique ID count below 0", plf_f21 },
		{ "PLF-F22 unique ID count into the layer IDs", plf_f22 },
		{ "PLF-F23 wheel flag count into the layer IDs", plf_f23 },
		{ "PLF-F24 numeral count past the data", plf_f24 },
		{ "PLF-F25 numeral entry cut short", plf_f25 },
		{ "PLF-F26 activity length into the layer IDs", plf_f26 },
		{ "PLF-F27 speed-up count into the layer IDs", plf_f27 },
		{ "PLF-F28 speed-up count below 0", plf_f28 },
		{ "PLF-F29 no layer ID section, parts count below 0", plf_f29 },
		{ "PLF-F30 parents in a loop through 0", plf_f30 },
		{ "PLF-F31 engine before v14, parts count below 0", plf_f31 },
		{ "PLF-L1 the save itself", plf_l1 },
		{ "PLF-L2 animation with no frames", plf_l2 },
		{ "PLF-L3 animation of 10000 frames not found", plf_l3 },
		{ "PLF-L5 record numbers 0, -1 and past the layer IDs", plf_l5 },
		{ "PLF-L6 parent not there, chain of parents", plf_l6 },
		{ "PLF-L7 no layer ID section, version 7", plf_l7 },
		{ "PLF-L8 one controller", plf_l8 },
		{ "PLF-L9 speed-up after activity", plf_l9 },
		{ "PLF-L10 unknown section at the end", plf_l10 },
		{ "PLF-L11 animation with no frames, a start and a time", plf_l11 },
		{ "PLF-L12 parent numbered 0", plf_l12 },
		{ "PLF-L13 engine before v14, one controller, version 0", plf_l13 },
	};
	return xc_run("PARTS-LOAD-FAILURE", cases, sizeof cases / sizeof cases[0], PLF_LIMIT);
}
