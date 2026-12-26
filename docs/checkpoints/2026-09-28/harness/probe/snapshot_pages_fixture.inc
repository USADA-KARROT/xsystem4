/* snapshot-pages: with the opt-in diagnostics on, each engine image that was
 * written gives a STAGE2_SNAP_PAGES line: how many of its pages the script can
 * still get at, how many it cannot, and of what kind (image_count_pages,
 * resume.c). Include after snapshot_thread_fixture.inc (it uses its helpers
 * and those of the fixtures that one names).
 *
 *   SG1 a state whose pages are counted by hand: loose strings, an object
 *       holding a string, two objects holding each other; and pages held only
 *       by a delegate, by a frame's environment, by the object and environment
 *       of a delegate call, by the delegate being called, by the stack, by a
 *       local page's struct pointer, by an integer with the number of a page
 *   SG2 the files written with the diagnostics on and off, in the background
 *       and in the call, are the same, byte for byte; off, no line is printed
 *   SG3 an image made by hand with values, frames, a stack and a frame record
 *       that name slots outside of the heap, empty slots, a page with a
 *       negative number of slots, no heap at all: the counts are right and
 *       nothing outside is read (the sanitizer's part)
 *   SG4 the structs with the most unreachable pages: eight, most first
 *   SG5 images written in the call (a player's save, XSYS4_SYNC_SNAPSHOTS) have
 *       the line of the one written in the background; a failed write has none
 * snapshot-pages-file (not in the list of modes) counts the image that
 * XS4_PAGES_IMAGE names, reads it back, writes it again and counts that.
 */

/* The numbers of the n-th STAGE2_SNAP_PAGES line of a run's output; top[0]
 * is the only struct taken from it. */
static bool sg_line(int n, struct image_page_count *c)
{
	const char *l = ru_out;
	for (int i = 0; (l = strstr(l, "STAGE2_SNAP_PAGES ")) && i < n; i++)
		l++;
	memset(c, 0, sizeof *c);
	int reach;
	const char *p = l ? strstr(l, " pages=") : NULL;
	if (!p || sscanf(p, " pages=%d reach=%d unreach=%d unreach_roots=%d globals=%d/%d locals=%d/%d string=%d/%d"
			 " array=%d/%d struct=%d/%d delegate=%d/%d top=%d:%d", &c->pages, &reach, &c->unreachable,
			 &c->unreachable_roots, &c->kind[0].reachable, &c->kind[0].unreachable,
			 &c->kind[1].reachable, &c->kind[1].unreachable, &c->kind[2].reachable,
			 &c->kind[2].unreachable, &c->kind[3].reachable, &c->kind[3].unreachable,
			 &c->kind[4].reachable, &c->kind[4].unreachable, &c->kind[5].reachable,
			 &c->kind[5].unreachable, &c->top[0].no, &c->top[0].pages) < 16)
		return false;
	c->done = reach + c->unreachable == c->pages;
	return c->done;
}

/* ---- SG1 ---------------------------------------------------------------- */

static void sg_save(void)
{
	st_perf_on();
	st_sync(false);
	printf("SG saved=%d\n", ri_save("103.asd"));
	vm_wait_image_writes("probe");
}

/* An object of the struct of two or more ints, every member -1. */
static int sg_object(void)
{
	int slot = alloc_struct(ru_objs.st);
	heap_ref(slot);
	for (int i = 0; i < heap[slot].page->nr_vars; i++)
		heap[slot].page->values[i].i = -1;
	return slot;
}

/* A local page of the function fno with one slot, -1. */
static int sg_local(int fno)
{
	struct page *page = alloc_page(LOCAL_PAGE, fno, 1);
	page->local.struct_ptr = -1;
	page->values[0].i = -1;
	int slot = heap_alloc_page(page);
	heap_ref(slot);
	return slot;
}

/* A delegate of one entry: obj, a function whose number is not that of a slot
 * in use, no environment. */
static int sg_delegate(int obj)
{
	int fno = ain->nr_functions - 1;
	while (fno > 0 && (size_t)fno < heap_size && HEAP_REF(fno))
		fno--;
	struct page *page = alloc_page(DELEGATE_PAGE, 0, 3);
	page->values[0].i = obj;
	page->values[1].i = fno;
	page->values[2].i = -1;
	int slot = heap_alloc_page(page);
	heap_ref(slot);
	return slot;
}

static int sg1(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	struct image_page_count a, b;
	int st = ru_elsewhere(sg_save);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the first save ended with status %d", st);
	SP_CHECK(sg_line(0, &a), "no line for the first state");

	/* nothing holds these: 3 strings; an object and its string; 2 objects
	 * that hold each other (neither is a root) */
	for (int i = 0; i < 3; i++)
		ru_string("snapshot-pages: loose");
	int holder = sg_object();
	heap[holder].page->values[0].i = ru_string("snapshot-pages: in a loose object");
	int ring1 = sg_object(), ring2 = sg_object();
	heap[ring1].page->values[1].i = ring2;
	heap[ring2].page->values[1].i = ring1;

	/* on the stack: a delegate with an object, a string, an int array one of
	 * whose numbers is that of a string */
	stack_push(sg_delegate(sg_object()));
	stack_push(ru_string("snapshot-pages: on the stack"));
	union vm_value dims = { .i = 2 };
	int array = heap_alloc_page(alloc_array(1, &dims, AIN_ARRAY_INT, -1, false));
	heap_ref(array);
	heap[array].page->values[0].i = -1;
	heap[array].page->values[1].i = ru_string("snapshot-pages: a number names it");
	stack_push(array);
	/* the top frame: an environment with a string and a struct pointer, a
	 * delegate being called; the bottom one: a delegate call's object and
	 * environment */
	struct function_call *top = &call_stack[call_stack_ptr - 1], *bottom = &call_stack[0];
	int env = sg_local(bottom->fno);
	heap[env].page->values[0].i = ru_string("snapshot-pages: in an environment");
	heap[env].page->local.struct_ptr = sg_object();
	top->env_page = env;
	top->is_delegate_call = true;
	top->resumed = true;
	top->resume_dg_page = sg_delegate(-1);
	bottom->delegate_obj_ref = sg_object();
	bottom->delegate_env_ref = sg_local(bottom->fno);

	st = ru_elsewhere(sg_save);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the second save ended with status %d", st);
	SP_CHECK(sg_line(0, &b), "no line for the second state");
	static const struct { int kind, reachable, unreachable; const char *name; } want[] = {
		{ RSAVE_GLOBALS, 0, 0, "globals" },
		{ RSAVE_LOCALS, 2, 0, "locals" },	/* the two environments */
		{ RSAVE_STRING, 3, 4, "string" },	/* stack, number, environment; 3 loose, 1 in the object */
		{ RSAVE_ARRAY, 1, 0, "array" },
		{ RSAVE_STRUCT, 3, 3, "struct" },	/* delegate's, struct pointer's, delegate call's; holder, ring */
		{ RSAVE_DELEGATE, 2, 0, "delegate" },	/* on the stack, being called */
	};
	for (int i = 0; i < 6; i++) {
		int k = want[i].kind;
		int r = b.kind[k].reachable - a.kind[k].reachable, u = b.kind[k].unreachable - a.kind[k].unreachable;
		printf("SG1 %s: %d reachable, %d unreachable more\n", want[i].name, r, u);
		RU_EXPECT(r == want[i].reachable && u == want[i].unreachable, "%s: want %d and %d", want[i].name,
			  want[i].reachable, want[i].unreachable);
	}
	RU_EXPECT(b.pages - a.pages == 18, "%d pages more, want 18", b.pages - a.pages);
	RU_EXPECT(b.unreachable - a.unreachable == 7, "%d unreachable more, want 7", b.unreachable - a.unreachable);
	/* the 3 loose strings and the holder */
	RU_EXPECT(b.unreachable_roots - a.unreachable_roots == 4, "%d roots more, want 4",
		  b.unreachable_roots - a.unreachable_roots);
	/* ru_image's object is loose too */
	RU_EXPECT(a.kind[RSAVE_STRUCT].unreachable == 1 && b.top[0].no == ru_objs.st && b.top[0].pages == 4,
		  "the most unreachable struct is %d with %d pages, want %d with 4", b.top[0].no, b.top[0].pages, ru_objs.st);
	return ru_bad;
}

/* ---- SG2 ---------------------------------------------------------------- */

static void sg2_run(void)
{
	char path[PATH_MAX], kept[PATH_MAX], name[32];
	setvbuf(stdout, NULL, _IOLBF, 0);
	ri_path(path, sizeof path, "103.asd");
	for (int i = 0; i < 4; i++) {
		bool on = i >= 2;
		if (on)
			setenv("XSYS4_STAGE2_PERF", "1", 1);
		else
			unsetenv("XSYS4_STAGE2_PERF");
		perf_trace_init();
		st_sync(i & 1);
		if (i == 2)
			printf("SG diagnostics on\n");
		printf("SG saved=%d\n", ri_save("103.asd"));
		vm_wait_image_writes("probe");
		snprintf(name, sizeof name, "kept%d.asd", i);
		ri_path(kept, sizeof kept, name);
		rename(path, kept);
	}
}

static int sg2(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(5000), "no state");
	int st = ru_elsewhere(sg2_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the saves ended with status %d", st);
	RU_EXPECT(st_count("SG saved=1") == 4, "a save was reported failed");
	const char *on = strstr(ru_out, "SG diagnostics on"), *first = strstr(ru_out, "STAGE2_SNAP");
	RU_EXPECT(on && first && first > on, "a line was printed with the diagnostics off");
	RU_EXPECT(st_count("STAGE2_SNAP_PAGES ") == 2, "%d lines, want 2", st_count("STAGE2_SNAP_PAGES "));
	RU_EXPECT(st_same_files("kept0.asd", "kept2.asd"), "in the background: on and off differ");
	RU_EXPECT(st_same_files("kept1.asd", "kept3.asd"), "in the call: on and off differ");
	RU_EXPECT(st_same_files("kept0.asd", "kept1.asd"), "in the background and in the call differ");
	return ru_bad;
}

/* ---- SG3, SG4 ------------------------------------------------------------- */

/* A page of an image, of exactly the size it needs. */
static void *sg_page(enum rsave_heap_tag tag, const char *name, int struct_ptr, int nr, const int32_t *slots)
{
	size_t n = nr * sizeof(int32_t);
	int32_t *to;
	void *page;
	switch (tag) {
	case RSAVE_GLOBALS:
	case RSAVE_LOCALS: {
		struct rsave_heap_frame *o = xcalloc(1, sizeof *o + n);
		o->func.name = tag == RSAVE_LOCALS ? strdup(name) : NULL;
		o->struct_ptr = struct_ptr;
		o->nr_slots = nr;
		to = o->slots;
		page = o;
		break;
	}
	case RSAVE_ARRAY: {
		struct rsave_heap_array *o = xcalloc(1, sizeof *o + n);
		o->struct_type.name = strdup(name);
		o->nr_slots = nr;
		to = o->slots;
		page = o;
		break;
	}
	case RSAVE_STRUCT: {
		struct rsave_heap_struct *o = xcalloc(1, sizeof *o + n);
		o->ctor.name = strdup("");
		o->dtor.name = strdup("");
		o->struct_type.name = strdup(name);
		o->nr_slots = nr;
		to = o->slots;
		page = o;
		break;
	}
	case RSAVE_DELEGATE: {
		struct rsave_heap_delegate *o = xcalloc(1, sizeof *o + n);
		o->nr_slots = nr;
		to = o->slots;
		page = o;
		break;
	}
	default: {
		struct rsave_heap_string *o = xcalloc(1, sizeof *o + 1);
		o->len = 1;
		to = NULL;
		page = o;
		break;
	}
	}
	*(enum rsave_heap_tag*)page = tag;
	if (to && n)
		memcpy(to, slots, n);
	return page;
}

static struct rsave *sg_image(int nr_heap, int stack_size, const int32_t *stack_values, const char *comment)
{
	struct rsave *rs = xcalloc(1, sizeof *rs);
	rs->version = 9;
	rs->key = strdup("k");
	rs->nr_heap_objs = nr_heap;
	rs->heap = malloc(nr_heap * sizeof(void*));
	for (int i = 0; i < nr_heap; i++)
		rs->heap[i] = rsave_null;
	rs->stack_size = stack_size;
	rs->stack = malloc(stack_size * sizeof(int32_t));
	if (stack_size)
		memcpy(rs->stack, stack_values, stack_size * sizeof(int32_t));
	rs->nr_call_frames = 2;
	rs->call_frames = xcalloc(2, sizeof *rs->call_frames);
	rs->call_frames[0].type = RSAVE_CALL_STACK_BOTTOM;
	rs->call_frames[1].type = RSAVE_FUNCTION_CALL;
	rs->call_frames[1].local_ptr = -1;
	rs->call_frames[1].struct_ptr = -1;
	rs->nr_comments = 1;
	rs->comments = xcalloc(1, sizeof(char*));
	rs->comments[0] = strdup(comment);
	return rs;
}

static struct rsave *sg3_image(const char *comment)
{
	static const int32_t globals[] = { 2, 10, -1, INT32_MAX, INT32_MIN, 1000000 };
	static const int32_t object[] = { 3, 0 }, frames_object[] = { 99 }, loose[] = { 7, 6 };
	static const int32_t array[] = { 10, INT32_MAX, 7 }, delegate[] = { 1, 2, 3 };
	static const int32_t values[] = { INT32_MIN, 10, -7, 4000000 };
	struct rsave *rs = sg_image(10, 4, values, comment);
	/* slot 0 is empty */
	rs->heap[1] = sg_page(RSAVE_GLOBALS, NULL, 0, 6, globals);
	rs->heap[2] = sg_page(RSAVE_STRUCT, ain->structures[0].name, 0, 2, object);
	rs->heap[3] = sg_page(RSAVE_STRING, NULL, 0, 0, NULL);
	rs->heap[4] = sg_page(RSAVE_LOCALS, "f", 5, 0, NULL);
	rs->heap[5] = sg_page(RSAVE_STRUCT, ain->structures[0].name, 0, 1, frames_object);
	/* not reached: 6 holds itself and 7; 8 holds 7; 9 */
	rs->heap[6] = sg_page(RSAVE_STRUCT, ain->structures[1].name, 0, 2, loose);
	rs->heap[7] = sg_page(RSAVE_STRING, NULL, 0, 0, NULL);
	rs->heap[8] = sg_page(RSAVE_ARRAY, "", 0, 3, array);
	rs->heap[9] = sg_page(RSAVE_DELEGATE, NULL, 0, 3, delegate);
	rs->call_frames[0].local_ptr = 9;	/* the bottom entry is no frame */
	rs->call_frames[1].local_ptr = 4;
	rs->call_frames[1].struct_ptr = INT32_MAX;
	return rs;
}

static void sg3_expect(const char *what, struct rsave *rs, int pages, int unreachable, int roots)
{
	struct image_page_count c;
	image_count_pages(rs, &c);
	printf("SG3 %s: %d pages, %d unreachable, %d roots\n", what, c.pages, c.unreachable, c.unreachable_roots);
	RU_EXPECT(c.done && c.pages == pages && c.unreachable == unreachable && c.unreachable_roots == roots,
		  "%s: want %d, %d, %d", what, pages, unreachable, roots);
	int sum = 0;
	for (int i = 0; i < IMAGE_PAGE_KINDS; i++)
		sum += c.kind[i].reachable + c.kind[i].unreachable;
	RU_EXPECT(sum == c.pages, "%s: the kinds add up to %d", what, sum);
	rsave_free(rs);
}

static int sg3(void)
{
	ru_bad = 0;
	sg3_expect("no frame record", sg3_image("a comment"), 9, 4, 2);
	sg3_expect("a frame record outside of the heap",
		   sg3_image("xsystem4-frames 1 1|0 2147483647 -2147483648 10 -1 0 0"), 9, 4, 2);
	sg3_expect("a frame record that does not parse", sg3_image("xsystem4-frames 1 1|0 8 8"), 9, 4, 2);
	sg3_expect("a frame record of more frames", sg3_image("xsystem4-frames 1 9|0 8 8 8 8 0 0"), 9, 4, 2);
	/* the environment 8 and its 7 are reached; 6 (held by itself) and 9 not */
	sg3_expect("a frame record with an environment", sg3_image("xsystem4-frames 1 1|0 8 0 0 0 0 0"), 9, 2, 1);
	struct rsave *rs = sg3_image("a comment");
	((struct rsave_heap_array*)rs->heap[8])->nr_slots = -1;
	sg3_expect("a page of -1 slots", rs, 9, 4, 2);
	rs = sg3_image("a comment");
	rs->call_frames[1].local_ptr = -5;
	sg3_expect("a frame without its page", rs, 9, 6, 3);	/* 4 holds 5 */
	sg3_expect("no heap", sg_image(0, 0, NULL, "a comment"), 0, 0, 0);
	return ru_bad;
}

static char sg4_want[256];

static void sg4_run(void)
{
	st_perf_on();
	int nos[11], n = 0;
	for (int i = 0; i < ain->nr_structures && n < 11; i++) {
		if (ain->structures[i].name[0] && ain_get_struct(ain, ain->structures[i].name) == i)
			nos[n++] = i;
	}
	/* i + 1 pages of nos[i], 20 of no struct, 1 of a struct not in the ain */
	struct rsave *rs = sg_image(11 * 12 / 2 + 21, 0, NULL, "a comment");
	int slot = 0;
	for (int i = 0; i < 11; i++) {
		for (int k = 0; k <= i; k++)
			rs->heap[slot++] = sg_page(RSAVE_STRUCT, ain->structures[nos[i]].name, 0, 0, NULL);
	}
	for (int i = 0; i < 20; i++)
		rs->heap[slot++] = sg_page(RSAVE_STRUCT, "", 0, 0, NULL);
	rs->heap[slot++] = sg_page(RSAVE_STRUCT, "no such struct", 0, 0, NULL);
	struct image_page_count c;
	image_count_pages(rs, &c);
	perf_trace_snapshot_pages("sg4", &c);
	rsave_free(rs);
	int len = snprintf(sg4_want, sizeof sg4_want, "SG want  top=-1:21");
	for (int i = 10; i > 3; i--)
		len += snprintf(sg4_want + len, sizeof sg4_want - len, ",%d:%d", nos[i], i + 1);
	printf("%s\n", sg4_want);
}

static int sg4(void)
{
	ru_bad = 0;
	int st = ru_elsewhere(sg4_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the count ended with status %d", st);
	const char *want = strstr(ru_out, "SG want  top="), *got = strstr(ru_out, " top=");
	size_t n = want ? strcspn(want + 8, "\n") : 0;
	RU_EXPECT(n > 20 && got && got < want && !strncmp(got, want + 8, n) && got[n] == '\n', "not the structs wanted");
	RU_EXPECT(strstr(ru_out, " pages=87 reach=0 unreach=87 unreach_roots=87 "), "not 87 pages, all unreachable roots");
	return ru_bad;
}

/* ---- SG5 ---------------------------------------------------------------- */

static void sg5_run(void)
{
	st_perf_on();
	st_sync(false);
	printf("SG saved=%d\n", ri_save("103.asd"));
	vm_wait_image_writes("probe");
	printf("SG saved=%d\n", ri_save("SaveData01.asd"));
	st_sync(true);
	printf("SG saved=%d\n", ri_save("103.asd"));
	chmod(sp_dir, 0500);
	printf("SG not saved=%d\n", ri_save("SaveData02.asd"));
	st_sync(false);
	printf("SG handed over=%d\n", ri_save("102.asd"));
	vm_wait_image_writes("probe");
	chmod(sp_dir, 0700);
}

static int sg5(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(1000), "no state");
	int st = ru_elsewhere(sg5_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the saves ended with status %d", st);
	RU_EXPECT(st_count("SG saved=1") == 3 && strstr(ru_out, "SG not saved=0") && strstr(ru_out, "SG handed over=1"),
		  "the saves were not reported as they should be");
	RU_EXPECT(st_count("STAGE2_SNAP_PAGES ") == 3, "%d lines, want 3", st_count("STAGE2_SNAP_PAGES "));
	RU_EXPECT(strstr(ru_out, "file=SaveData01.asd count_ms="), "no line for the player's save");
	struct image_page_count c[3];
	bool all = sg_line(0, &c[0]) && sg_line(1, &c[1]) && sg_line(2, &c[2]);
	RU_EXPECT(all && c[0].unreachable >= 1000 && !memcmp(&c[0], &c[1], sizeof c[0]) && !memcmp(&c[0], &c[2], sizeof c[0]),
		  "the lines do not have the same numbers");
	return ru_bad;
}

static int test_snapshot_pages(void)
{
	sp_setup_dir();
	sp_run("SG1 a state counted by hand", sg1);
	sp_run("SG2 the same files with the diagnostics on and off", sg2);
	sp_run("SG3 values outside of the heap", sg3);
	sp_run("SG4 the structs with the most unreachable pages", sg4);
	sp_run("SG5 written in the call, and a failed write", sg5);
	sp_remove_dir();
	printf("SNAPSHOT-PAGES summary: %d/%d case(s) failed\n", sp_failed_cases, sp_cases);
	return sp_failed_cases ? 1 : 0;
}

/* ---- snapshot-pages-file ---------------------------------------------------- */

static bool sg_count_file(const char *file, char *key, size_t key_size)
{
	struct rsave *rs = ri_read_rsave(file);
	if (!rs)
		return false;
	struct image_page_count c;
	image_count_pages(rs, &c);
	perf_trace_snapshot_pages(file, &c);
	if (key)
		snprintf(key, key_size, "%s", rs->key);
	rsave_free(rs);
	return c.done;
}

static int test_snapshot_pages_file(void)
{
	const char *image = getenv("XS4_PAGES_IMAGE");
	size_t n = 0;
	uint8_t *data = image ? file_read(image, &n) : NULL;
	if (!data) {
		printf("SNAPSHOT-PAGES-FILE cannot read XS4_PAGES_IMAGE\n");
		return 2;
	}
	sp_setup_dir();
	st_perf_on();
	config.save_format = SAVE_FORMAT_RSM;
	char key[256];
	bool ok = ru_put_bytes("given.asd", data, n) && sg_count_file("given.asd", key, sizeof key);
	free(data);
	ok = ok && vm_load_image(key, "given.asd");
	if (ok) {
		ok = ri_save("103.asd");
		vm_wait_image_writes("probe");
		ok = ok && sg_count_file("103.asd", NULL, 0);
	}
	printf("SNAPSHOT-PAGES-FILE %s\n", ok ? "done" : "failed");
	fflush(stdout);
	call_stack_ptr = 0;
	sp_remove_dir();
	_exit(ok ? 0 : 1);
}
