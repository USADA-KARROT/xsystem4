/* resume-prune: the pages of an image that nothing leads to are dropped when it
 * is read back (drop_unreachable_pages, resume.c), and nothing else is.
 * Include after snapshot_pages_fixture.inc (it uses its helpers and those of
 * the fixtures that one names).
 *
 *   RP1 a state counted by hand. Dropped: loose strings, an object and its
 *       string, two objects holding each other, a delegate that names an
 *       object in use. Kept, though only one thing leads to each: a delegate
 *       and its object, a string and an array on the stack; a frame's
 *       environment, its string and its struct pointer; the object and the
 *       environment of a delegate call; a string that only an integer names.
 *       (An image written inside a delegate call, with the delegate itself, is
 *       in resume-frames, which goes on running after the load.) What is kept
 *       is the same, page for page, with its reference counts, in the image
 *       written next; the stack and the frame record too. Reading that one
 *       back drops nothing, and the image written after that is the same, byte
 *       for byte. The line STAGE2_RESUME_PRUNE has the numbers.
 *   RP2 nothing is dropped with XSYS4_KEEP_UNREACHABLE=1, or while a free or
 *       an allocation is under way
 *   RP3 the lists from an object to the delegates that name it are those of
 *       the pages kept: freeing the object clears the entry of the one kept
 *   RP4 100000 loose pages; then a long run of allocations and frees in a
 *       random order: the free list has each free slot once
 *   RP5 an image made while the heap had more slots than it has now: the
 *       ones at its end are empty, and the same pages are dropped
 * resume-prune-file (not in the list of modes) does RP1's comparison and RP4's
 * run with the image XS4_PAGES_IMAGE names, and prints the time taken.
 */

/* Each free slot is on the free list once. */
static bool rp_free_list(const char *when)
{
	uint8_t *seen = xcalloc(heap_size, 1);
	size_t listed = 0, free_slots = 0;
	bool ok = true;
	for (int32_t s = heap_free_head; s >= 0; s = (int32_t)heap[s].seq) {
		if ((size_t)s >= heap_size || s < 2 || heap[s].ref || seen[s]) {
			printf("  RP free list %s: slot %d is %s\n", when, s, (size_t)s < heap_size && s >= 2 && seen[s] ? "on it twice" : "not free");
			ok = false;
			break;
		}
		seen[s] = 1;
		listed++;
	}
	for (size_t i = 2; i < heap_size; i++)
		free_slots += !heap[i].ref;
	if (listed != free_slots || heap_free_count != free_slots) {
		printf("  RP free list %s: %zu slots on it, %zu free, counted as %zu\n", when, listed, free_slots, heap_free_count);
		ok = false;
	}
	free(seen);
	return ok;
}

static bool rp_same_page(void *a, void *b)
{
	enum rsave_heap_tag tag = *(enum rsave_heap_tag*)a;
	if (tag != *(enum rsave_heap_tag*)b)
		return false;
	/* the kinds of page start with the same fields: tag, references, number */
	struct rsave_heap_string *x = a, *y = b;
	if (x->ref != y->ref || x->seq != y->seq)
		return false;
	int32_t n = 0, m = 0;
	const int32_t *s = NULL, *t = NULL;
	switch (tag) {
	case RSAVE_STRING:
		return x->len == y->len && !memcmp(x->text, y->text, x->len);
	case RSAVE_GLOBALS:
	case RSAVE_LOCALS: {
		struct rsave_heap_frame *f = a, *g = b;
		if (f->struct_ptr != g->struct_ptr || (f->func.name && strcmp(f->func.name, g->func.name)))
			return false;
		n = f->nr_slots, m = g->nr_slots, s = f->slots, t = g->slots;
		break;
	}
	case RSAVE_ARRAY: {
		struct rsave_heap_array *f = a, *g = b;
		if (f->rank_minus_1 != g->rank_minus_1 || f->data_type != g->data_type
		    || strcmp(f->struct_type.name, g->struct_type.name))
			return false;
		n = f->nr_slots, m = g->nr_slots, s = f->slots, t = g->slots;
		break;
	}
	case RSAVE_STRUCT: {
		struct rsave_heap_struct *f = a, *g = b;
		if (strcmp(f->struct_type.name, g->struct_type.name))
			return false;
		n = f->nr_slots, m = g->nr_slots, s = f->slots, t = g->slots;
		break;
	}
	case RSAVE_DELEGATE: {
		struct rsave_heap_delegate *f = a, *g = b;
		n = f->nr_slots, m = g->nr_slots, s = f->slots, t = g->slots;
		break;
	}
	default:
		return true;
	}
	return n == m && (n <= 0 || !memcmp(s, t, n * sizeof *s));
}

/* Every page of b is the one of a; the pages a has and b has not are as many
 * as a's count calls unreachable; stack and frame records are the same. */
static bool rp_compare(const char *a, const char *b, int *dropped)
{
	struct rsave *x = ri_read_rsave(a), *y = ri_read_rsave(b);
	bool ok = x && y;
	int gone = 0, differ = 0, extra = 0;
	for (int i = 0; ok && i < x->nr_heap_objs; i++) {
		bool in_x = x->heap[i] != (void*)rsave_null, in_y = i < y->nr_heap_objs && y->heap[i] != (void*)rsave_null;
		gone += in_x && !in_y;
		extra += in_y && !in_x;
		differ += in_x && in_y && !rp_same_page(x->heap[i], y->heap[i]);
	}
	struct image_page_count c = { 0 }, d = { 0 };
	if (ok) {
		image_count_pages(x, &c);
		image_count_pages(y, &d);
		bool head = x->stack_size == y->stack_size && !memcmp(x->stack, y->stack, x->stack_size * sizeof *x->stack)
			&& x->nr_call_frames == y->nr_call_frames;
		bool record = !x->nr_comments || (y->nr_comments
			&& !strcmp(x->comments[x->nr_comments - 1], y->comments[y->nr_comments - 1]));
		printf("RP %s -> %s: %d pages, %d of them unreachable; %d gone, %d differ, %d new; stack %s, frames %s, next number %s; %d unreachable after\n",
		       a, b, c.pages, c.unreachable, gone, differ, extra, head ? "same" : "DIFFERENT",
		       record ? "same" : "DIFFERENT", x->next_seq == y->next_seq ? "same" : "later", d.unreachable);
		ok = !differ && !extra && head && record && gone == c.unreachable && d.unreachable == 0
			&& d.pages == c.pages - c.unreachable;
	}
	if (x)
		rsave_free(x);
	if (y)
		rsave_free(y);
	*dropped = gone;
	return ok;
}

static bool rp_save(const char *file)
{
	st_sync(true);
	return ri_save(file);
}

static bool rp_load(const char *file, bool keep)
{
	if (keep)
		setenv("XSYS4_KEEP_UNREACHABLE", "1", 1);
	else
		unsetenv("XSYS4_KEEP_UNREACHABLE");
	return vm_load_image(RI_KEY, file);
}

/* ---- RP1, RP2, RP3 --------------------------------------------------------- */

static struct { int kept[16], nr_kept, loose[16], nr_loose, object, named; } rp;

static int rp_keep(int slot) { return rp.kept[rp.nr_kept++] = slot; }
static int rp_lose(int slot) { return rp.loose[rp.nr_loose++] = slot; }

static void rp_state(void)
{
	for (int i = 0; i < 3; i++)
		rp_lose(ru_string("resume-prune: loose"));
	int holder = rp_lose(sg_object());
	heap[holder].page->values[0].i = rp_lose(ru_string("resume-prune: in a loose object"));
	int ring1 = rp_lose(sg_object()), ring2 = rp_lose(sg_object());
	heap[ring1].page->values[1].i = ring2;
	heap[ring2].page->values[1].i = ring1;

	rp.object = rp_keep(sg_object());
	rp.named = rp_keep(sg_delegate(rp.object));
	stack_push(rp.named);
	rp_lose(sg_delegate(rp.object));
	stack_push(rp_keep(ru_string("resume-prune: on the stack")));
	union vm_value dims = { .i = 2 };
	int array = rp_keep(heap_alloc_page(alloc_array(1, &dims, AIN_ARRAY_INT, -1, false)));
	heap_ref(array);
	heap[array].page->values[0].i = -1;
	heap[array].page->values[1].i = rp_keep(ru_string("resume-prune: a number names it"));
	stack_push(array);
	struct function_call *top = &call_stack[call_stack_ptr - 1], *bottom = &call_stack[0];
	int env = rp_keep(sg_local(bottom->fno));
	heap[env].page->values[0].i = rp_keep(ru_string("resume-prune: in an environment"));
	heap[env].page->local.struct_ptr = rp_keep(sg_object());
	top->env_page = env;
	bottom->delegate_obj_ref = rp_keep(sg_object());
	bottom->delegate_env_ref = rp_keep(sg_local(bottom->fno));
}

static int rp_in_use(const int *slots, int n)
{
	int used = 0;
	for (int i = 0; i < n; i++)
		used += heap[slots[i]].ref != 0;
	return used;
}

static void rp1_run(void)
{
	st_perf_on();
	bool ok = rp_save("before.asd") && rp_load("before.asd", false);
	printf("RP loaded=%d\n", ok);
	printf("RP kept %d of %d, loose left %d of %d\n", rp_in_use(rp.kept, rp.nr_kept), rp.nr_kept,
	       rp_in_use(rp.loose, rp.nr_loose), rp.nr_loose);
	int gone, none = -1;
	printf("RP free list=%d\n", rp_free_list("after the load"));
	printf("RP written again=%d\n", ri_save("after.asd") && rp_compare("before.asd", "after.asd", &gone));
	printf("RP gone=%d\n", gone);
	printf("RP second load=%d\n", rp_load("after.asd", false) && ri_save("again.asd") && rp_compare("after.asd", "again.asd", &none));
	printf("RP second gone=%d same bytes=%d\n", none, st_same_files("after.asd", "again.asd"));
}

static int rp1(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	rp_state();
	int st = ru_elsewhere(rp1_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the loads ended with status %d", st);
	/* ru_image leaves a loose string, object and array */
	static const char *const want[] = {
		"RP loaded=1\n", "RP kept 10 of 10, loose left 0 of 8\n", "RP free list=1\n", "RP written again=1\n",
		" frames same, next number same; 0 unreachable after\n", "RP gone=11\n", "RP second load=1\n", "RP second gone=0 same bytes=1\n", " dropped=11 us=", " dropped=0 us=",
	};
	for (unsigned i = 0; i < sizeof want / sizeof *want; i++)
		RU_EXPECT(strstr(ru_out, want[i]), "not found: %s", want[i]);
	RU_EXPECT(st_count("STAGE2_RESUME_PRUNE ") == 2, "%d lines, want 2", st_count("STAGE2_RESUME_PRUNE "));
	return ru_bad;
}

static void rp2_run(void)
{
	st_perf_on();
	printf("RP saved=%d\n", rp_save("before.asd"));
	for (int i = 0; i < 4; i++) {
		if (i == 1)
			heap_gc_inhibit();
		bool was = i == 2 && heap_set_defer_frees(true);
		bool ok = rp_load("before.asd", i == 0);
		if (i == 1)
			heap_gc_allow();
		if (i == 2)
			heap_set_defer_frees(was);
		printf("RP way %d: loaded %d, kept %d, loose left %d\n", i, ok, rp_in_use(rp.kept, rp.nr_kept),
		       rp_in_use(rp.loose, rp.nr_loose));
	}
}

static int rp2(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	rp_state();
	int st = ru_elsewhere(rp2_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the loads ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "RP way 0: loaded 1, kept 10, loose left 8\n"), "with XSYS4_KEEP_UNREACHABLE=1");
	RU_EXPECT(strstr(ru_out, "RP way 1: loaded 1, kept 10, loose left 8\n"), "with the collector held off");
	RU_EXPECT(strstr(ru_out, "RP way 2: loaded 1, kept 10, loose left 8\n"), "during a free");
	RU_EXPECT(strstr(ru_out, "RP way 3: loaded 1, kept 10, loose left 0\n"), "with nothing in the way");
	RU_EXPECT(st_count("STAGE2_RESUME_PRUNE ") == 1, "%d lines, want 1", st_count("STAGE2_RESUME_PRUNE "));
	return ru_bad;
}

static void rp3_run(void)
{
	printf("RP saved and loaded=%d\n", rp_save("before.asd") && rp_load("before.asd", false));
	/* its destructor, if it has one, is not what this is about */
	ain->structures[ru_objs.st].destructor = -1;
	while (HEAP_REF(rp.object) > 0)
		heap_unref(rp.object);
	struct page *dg = heap[rp.named].page;
	printf("RP the delegate kept has %d entries\n", dg ? delegate_numof(dg) : -1);
	/* the slots of the pages dropped are used again */
	for (int i = 0; i < 100; i++)
		ru_string("resume-prune: new");
	printf("RP free list=%d\n", rp_free_list("after new strings"));
}

static int rp3(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	rp_state();
	int st = ru_elsewhere(rp3_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "it ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "RP saved and loaded=1\n") && strstr(ru_out, "RP the delegate kept has 0 entries\n")
		  && strstr(ru_out, "RP free list=1\n"), "the entry of a freed object stayed");
	return ru_bad;
}

/* ---- RP4 -------------------------------------------------------------------- */

static uint32_t rp_random(void)
{
	static uint32_t x = 2463534242u;
	x ^= x << 13;
	x ^= x >> 17;
	return x ^= x << 5;
}

/* n steps, each a new string or page or the release of one made before; then
 * all are released */
static bool rp_churn(int n)
{
	enum { HELD = 4096 };
	int held[HELD] = { 0 };
	size_t before = live_slots();
	bool ok = true;
	for (int i = 0; i < n + HELD; i++) {
		int k = i < n ? (int)(rp_random() % HELD) : i - n;
		if (held[k]) {
			ok &= HEAP_REF(held[k]) == 1;
			heap_unref(held[k]);
			held[k] = 0;
		} else if (i < n) {
			held[k] = rp_random() & 1 ? heap_alloc_string(make_string("x", 1))
				: heap_alloc_page(alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, 1 + rp_random() % 20));
		}
	}
	if (live_slots() != before) {
		printf("  RP %zu slots in use after the run, %zu before\n", live_slots(), before);
		ok = false;
	}
	return rp_free_list("after the run") && ok;
}

static void rp4_run(void)
{
	st_perf_on();
	bool ok = rp_save("before.asd") && rp_load("before.asd", false);
	size_t used = live_slots();
	printf("RP loaded=%d run=%d\n", ok, rp_churn(400000));
	int gone;
	printf("RP same after the run=%d\n", used == live_slots() && ri_save("after.asd") && rp_compare("before.asd", "after.asd", &gone));
}

static int rp4(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(100000), "no state");
	rp_state();
	int st = ru_elsewhere(rp4_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "it ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "RP loaded=1 run=1\n") && strstr(ru_out, "RP same after the run=1\n"), "the heap is not in order after the run");
	RU_EXPECT(strstr(ru_out, " dropped=100011 "), "not 100011 pages dropped");
	return ru_bad;
}

/* ---- RP5 -------------------------------------------------------------------- */

static void rp5_run(void)
{
	st_perf_on();
	bool ok = rp_save("before.asd");
	struct rsave *rs = ok ? ri_read_rsave("before.asd") : NULL;
	int size = (int)heap_size * 2;
	ok = rs && rs->nr_heap_objs <= size;
	if (ok) {
		rs->heap = xrealloc(rs->heap, size * sizeof *rs->heap);
		for (int i = rs->nr_heap_objs; i < size; i++)
			rs->heap[i] = (void*)rsave_null;
		rs->nr_heap_objs = size;
		ok = ri_write_rsave(rs, "larger.asd");
	}
	ok = ok && rp_load("larger.asd", false) && heap_size < (size_t)size;
	int gone;
	printf("RP larger=%d, kept %d, loose left %d\n", ok && ri_save("after.asd") && rp_compare("larger.asd", "after.asd", &gone),
	       rp_in_use(rp.kept, rp.nr_kept), rp_in_use(rp.loose, rp.nr_loose));
}

static int rp5(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	rp_state();
	int st = ru_elsewhere(rp5_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "it ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "RP larger=1, kept 10, loose left 0\n") && strstr(ru_out, " dropped=11 "), "not the same pages");
	return ru_bad;
}

static int test_resume_prune(void)
{
	sp_setup_dir();
	sp_run("RP1 a state counted by hand", rp1);
	sp_run("RP2 nothing dropped when asked not to, or in the middle of a free", rp2);
	sp_run("RP3 the delegates that name an object", rp3);
	sp_run("RP4 allocations and frees after it", rp4);
	sp_run("RP5 an image of a larger heap", rp5);
	sp_remove_dir();
	printf("RESUME-PRUNE summary: %d/%d case(s) failed\n", sp_failed_cases, sp_cases);
	return sp_failed_cases ? 1 : 0;
}

/* ---- resume-prune-file -------------------------------------------------------- */

static int test_resume_prune_file(void)
{
	const char *image = getenv("XS4_PAGES_IMAGE");
	size_t n = 0;
	uint8_t *data = image ? file_read(image, &n) : NULL;
	if (!data) {
		printf("RESUME-PRUNE-FILE cannot read XS4_PAGES_IMAGE\n");
		return 2;
	}
	sp_setup_dir();
	st_perf_on();
	st_sync(true);
	config.save_format = SAVE_FORMAT_RSM;
	char key[256];
	bool ok = ru_put_bytes("given.asd", data, n);
	free(data);
	struct rsave *rs = ok ? ri_read_rsave("given.asd") : NULL;
	struct image_page_count c = { 0 };
	if (rs) {
		image_count_pages(rs, &c);
		snprintf(key, sizeof key, "%s", rs->key);
		rsave_free(rs);
	}
	/* as it is; live_slots leaves out slots 0 and 1 */
	ok = c.done && vm_load_image(key, "given.asd") && (int)live_slots() + 2 == c.pages - c.unreachable;
	printf("RESUME-PRUNE-FILE given: %d pages, %d reachable, %zu in use after the load\n", c.pages, c.pages - c.unreachable,
	       live_slots() + 2);
	/* as the engine writes it, all of it; then without */
	setenv("XSYS4_KEEP_UNREACHABLE", "1", 1);
	ok = ok && vm_load_image(key, "given.asd") && ri_save("before.asd");
	unsetenv("XSYS4_KEEP_UNREACHABLE");
	int gone = -1, none = -1;
	ok = ok && rp_load("before.asd", false) && rp_free_list("after the load") && ri_save("after.asd");
	ok = ok && rp_compare("before.asd", "after.asd", &gone);
	ok = ok && rp_load("after.asd", false) && ri_save("again.asd") && rp_compare("after.asd", "again.asd", &none)
		&& none == 0 && st_same_files("after.asd", "again.asd");
	ok = rp_churn(2000000) && ok;
	printf("RESUME-PRUNE-FILE %s: %d dropped, %d the second time\n", ok ? "PASS" : "FAIL", gone, none);
	fflush(stdout);
	call_stack_ptr = 0;
	sp_remove_dir();
	_exit(ok ? 0 : 1);
}
