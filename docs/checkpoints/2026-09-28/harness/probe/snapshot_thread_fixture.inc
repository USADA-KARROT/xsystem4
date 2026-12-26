/* snapshot-thread: the script's snapshots (100.asd, 102.asd, 103.asd) are
 * written on a thread of their own (resume.c). Include after
 * resume_write_fallback_fixture.inc (it uses the helpers of
 * resume_unreadable_fixture.inc and resume_image_fixture.inc).
 *
 * Each case runs in a process of its own (sp_run); the saves and reads run
 * in a further process with its output in a file (ru_elsewhere), with the
 * opt-in diagnostics on (XSYS4_STAGE2_PERF), whose STAGE2_SNAP line says how
 * each image was written (way=bg or way=sync).
 *   ST1 one state, written with XSYS4_SYNC_SNAPSHOTS=1 and in the background:
 *       the two files are the same, byte for byte; the first line says
 *       way=sync, the second way=bg
 *   ST2 written in the background and read back at once (no wait of the
 *       test's own): the read has the state written
 *   ST3 two writes in a row of the same file, no wait between: the file has
 *       the second state, no temporary file is left
 *   ST4 ExistSaveFile, CopySaveFile and DeleteSaveFile right after a write:
 *       the same answers and files as when it is written in the call; a
 *       deleted file does not come back
 *   ST5 vm_exit and a VM error while the write goes on: the program ends as
 *       it does (status 0 and 1), the file is whole and reads back, the log
 *       says the exit waited for it
 *   ST6 a save folder that cannot be written to: the write in the background
 *       is reported written (the call does not wait for it), the wait logs
 *       why it failed and that images are written in the call from now on;
 *       the next write is written in the call and reported failed
 *   ST7 XSYS4_SYNC_SNAPSHOTS: "1" writes in the call; "" and "0" do not
 *   ST8 names not in the list (SaveData01.asd, 104.asd, 1103.asd) are written
 *       in the call; 100.asd, 102.asd and 103.ASD in the background
 *   ST9, ST10, ST11 ExistSaveFile, DeleteSaveFile and CopySaveFile (its source
 *       and its destination) right after a snapshot, as the script calls them:
 *       a call about another file gives its answer while the write goes on
 *       (the write is finished after the call, by the test's own wait); a call
 *       about the file being written, in any case of its name, finds the
 *       write finished before it answers (the file is there, a deleted file
 *       does not come back, a copy to it is not written over)
 * snapshot-thread-measure (not in the list of modes) times the call for a
 * state of about half a million pages, written both ways, and the main
 * thread's time for a write followed by ExistSaveFile of another file.
 */

#define ST_FIRST "the first state of the snapshot-thread cases"
#define ST_SECOND "the second state of the snapshot-thread cases"

typedef bool (*st_name_fn)(struct string *);
typedef bool (*st_copy_fn)(struct string *, struct string *);

static void *st_system_fn(const char *name)
{
	extern struct static_library lib_system;
	for (int i = 0; lib_system.functions[i].name; i++) {
		if (!strcmp(lib_system.functions[i].name, name))
			return lib_system.functions[i].fun;
	}
	return NULL;
}

static void st_perf_on(void)
{
	/* the log and the case's own lines in the order they were made */
	setvbuf(stdout, NULL, _IOLBF, 0);
	setenv("XSYS4_STAGE2_PERF", "1", 1);
	perf_trace_init();
}

static void st_sync(bool on)
{
	if (on)
		setenv("XSYS4_SYNC_SNAPSHOTS", "1", 1);
	else
		unsetenv("XSYS4_SYNC_SNAPSHOTS");
}

/* A state: two frames, a few objects (ru_image, written once to seed.dat,
 * which is not a snapshot) and n strings more, each with its own text. */
static bool st_state(int n)
{
	config.save_format = SAVE_FORMAT_RSM;
	if (!ru_image("seed.dat"))
		return false;
	char text[64];
	for (int i = 0; i < n; i++) {
		snprintf(text, sizeof text, "snapshot-thread string %d of %d", i, n);
		ru_string(text);
	}
	return true;
}

/* A string of the program, on its stack, where a load finds it (one that
 * nothing leads to is not in the state a load goes on with). */
static int st_stack_string(const char *text)
{
	int slot = ru_string(text);
	stack_push(slot);
	return slot;
}

static bool st_has_string(const char *text)
{
	for (size_t i = 0; i < heap_size; i++) {
		if (HEAP_REF(i) > 0 && heap[i].type == VM_STRING && heap[i].s && !strcmp(heap[i].s->text, text))
			return true;
	}
	return false;
}

static int st_count(const char *text)
{
	int n = 0;
	for (const char *p = ru_out; (p = strstr(p, text)); p += strlen(text))
		n++;
	return n;
}

static bool st_same_files(const char *a, const char *b)
{
	size_t na, nb;
	uint8_t *da = ru_bytes(a, &na), *db = ru_bytes(b, &nb);
	bool same = da && db && na == nb && na > 64 && !memcmp(da, db, na);
	free(da);
	free(db);
	return same;
}

/* ---- ST1 ---------------------------------------------------------------- */

static void st1_save(void)
{
	st_perf_on();
	st_sync(true);
	printf("ST saved sync=%d\n", ri_save("103.asd"));
	char path[PATH_MAX], copy[PATH_MAX];
	ri_path(path, sizeof path, "103.asd");
	ri_path(copy, sizeof copy, "sync-103.asd");
	rename(path, copy);
	st_sync(false);
	printf("ST saved bg=%d\n", ri_save("103.asd"));
	vm_wait_image_writes("probe");
}

static int st1(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(2000), "no state");
	int st = ru_elsewhere(st1_save);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the saves ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "ST saved sync=1") && strstr(ru_out, "ST saved bg=1"), "a save was reported failed");
	RU_EXPECT(st_count("STAGE2_SNAP t_ms=") == 2 && strstr(ru_out, "file=103.asd way=sync")
		  && strstr(ru_out, "file=103.asd way=bg"), "the lines do not say one sync, one bg write");
	RU_EXPECT(st_count("STAGE2_SNAP_BG ") == 1 && strstr(ru_out, " ok=1"), "no STAGE2_SNAP_BG line with ok=1");
	RU_EXPECT(st_same_files("sync-103.asd", "103.asd"), "the two files differ");
	RU_EXPECT(!ru_file_exists("103.asd.xs4tmp"), "a temporary file was left");
	return ru_bad;
}

/* ---- ST2 ---------------------------------------------------------------- */

static void st2_save_load(void)
{
	st_perf_on();
	heap_ref(st_stack_string(ST_FIRST));
	printf("ST saved=%d\n", ri_save("103.asd"));
	bool loaded = vm_load_image(RU_KEY, "103.asd");
	bool first = loaded && st_has_string(ST_FIRST);
	printf("ST read back: %s, %s\n", loaded ? "loaded" : "not loaded", first ? "the state written" : "not the state written");
	fflush(stdout);
	call_stack_ptr = 0; /* nothing below may unwind these */
	_exit(loaded && first ? 0 : 3);
}

static int st2(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(20000), "no state");
	int st = ru_elsewhere(st2_save_load);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the save and read ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "ST saved=1") && strstr(ru_out, "way=bg"), "not saved in the background");
	RU_EXPECT(strstr(ru_out, "ST read back: loaded, the state written"), "the read does not have the state written");
	return ru_bad;
}

/* ---- ST3 ---------------------------------------------------------------- */

static void st3_save_twice(void)
{
	st_perf_on();
	int a = st_stack_string(ST_FIRST);
	heap_ref(a);
	printf("ST saved first=%d\n", ri_save("103.asd"));
	heap_unref(a);
	heap_ref(st_stack_string(ST_SECOND));
	printf("ST saved second=%d\n", ri_save("103.asd"));
	/* the same state, written in the call, for the bytes */
	st_sync(true);
	printf("ST saved control=%d\n", ri_save("control.dat"));
	st_sync(false);
	vm_wait_image_writes("probe");
}

static void st3_read_back(void)
{
	bool loaded = vm_load_image(RU_KEY, "103.asd");
	bool second = loaded && st_has_string(ST_SECOND);
	printf("ST read back: %s, %s\n", loaded ? "loaded" : "not loaded", second ? "the second state" : "not the second state");
	fflush(stdout);
	call_stack_ptr = 0;
	_exit(loaded && second ? 0 : 3);
}

static int st3(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(20000), "no state");
	int st = ru_elsewhere(st3_save_twice);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the saves ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "ST saved first=1") && strstr(ru_out, "ST saved second=1") && strstr(ru_out, "ST saved control=1"),
		  "a save was reported failed");
	RU_EXPECT(st_count("way=bg") == 2, "not two writes in the background");
	RU_EXPECT(strstr(ru_out, "STAGE2_SNAP_WAIT") && strstr(ru_out, "at=save"),
		  "the second write did not wait for the first (no STAGE2_SNAP_WAIT at=save)");
	RU_EXPECT(!ru_file_exists("103.asd.xs4tmp"), "a temporary file was left");
	RU_EXPECT(st_same_files("103.asd", "control.dat"), "the file is not the second state's image");
	int rst = ru_elsewhere(st3_read_back);
	RU_EXPECT(WIFEXITED(rst) && WEXITSTATUS(rst) == 0 && !ru_sanitizer(), "the file does not read back as the second state (status %d)", rst);
	return ru_bad;
}

/* ---- ST4 ---------------------------------------------------------------- */

static bool st4_sync;

static void st4_run(void)
{
	st_perf_on();
	st_sync(st4_sync);
	st_name_fn exist = (st_name_fn)st_system_fn("ExistSaveFile");
	st_name_fn del = (st_name_fn)st_system_fn("DeleteSaveFile");
	st_copy_fn copy = (st_copy_fn)st_system_fn("CopySaveFile");
	if (!exist || !del || !copy) {
		printf("ST no system functions\n");
		_exit(4);
	}
	struct string *name = make_string("103.asd", 7), *copy_name = make_string("copy.asd", 8);
	printf("ST saved=%d\n", ri_save("103.asd"));
	printf("ST exist=%d\n", exist(name));
	printf("ST saved=%d\n", ri_save("103.asd"));
	printf("ST copy=%d\n", copy(copy_name, name));
	printf("ST saved=%d\n", ri_save("103.asd"));
	printf("ST delete=%d\n", del(name));
	vm_wait_image_writes("probe");
	printf("ST exist after=%d\n", exist(name));
	fflush(stdout);
}

struct st4_result { bool ok; bool copy_same; bool gone; bool tmp; int waits; char answers[256]; };

static struct st4_result st4_once(bool sync)
{
	struct st4_result r = {0};
	st4_sync = sync;
	int st = ru_elsewhere(st4_run);
	r.ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer();
	char *p = r.answers;
	for (const char *l = ru_out; (l = strstr(l, "ST ")); l += 3) {
		const char *nl = strchr(l, '\n');
		int n = nl ? (int)(nl - l) : (int)strlen(l);
		if (p + n + 2 < r.answers + sizeof r.answers) {
			memcpy(p, l, n);
			p += n;
			*p++ = ';';
			*p = 0;
		}
	}
	r.waits = st_count("STAGE2_SNAP_WAIT");
	/* the copy was made from the second image: the file the third write
	 * left was deleted, so the copy is compared with the image of the same
	 * state written again */
	r.gone = !ru_file_exists("103.asd");
	r.tmp = ru_file_exists("103.asd.xs4tmp");
	r.copy_same = false;
	if (ru_file_exists("copy.asd")) {
		st_sync(true);
		r.copy_same = ri_save("again.dat") && st_same_files("copy.asd", "again.dat");
	}
	char path[PATH_MAX];
	ri_path(path, sizeof path, "copy.asd");
	unlink(path);
	ri_path(path, sizeof path, "again.dat");
	unlink(path);
	return r;
}

static int st4(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(60000), "no state");
	struct st4_result s = st4_once(true), b = st4_once(false);
	printf("ST4 in the call:       %s copy same=%d gone=%d tmp=%d waits=%d\n", s.answers, s.copy_same, s.gone, s.tmp, s.waits);
	printf("ST4 in the background: %s copy same=%d gone=%d tmp=%d waits=%d\n", b.answers, b.copy_same, b.gone, b.tmp, b.waits);
	RU_EXPECT(s.ok && b.ok, "a run ended badly");
	RU_EXPECT(!strcmp(s.answers, "ST saved=1;ST exist=1;ST saved=1;ST copy=1;ST saved=1;ST delete=1;ST exist after=0;"),
		  "in the call: unexpected answers");
	RU_EXPECT(!strcmp(s.answers, b.answers), "the answers differ");
	RU_EXPECT(s.copy_same && b.copy_same, "a copy is not the image");
	RU_EXPECT(s.gone && b.gone && !s.tmp && !b.tmp, "a deleted file came back or a temporary file was left");
	RU_EXPECT(s.waits == 0 && b.waits >= 1, "waits: %d in the call, %d in the background (want 0 and at least 1)", s.waits, b.waits);
	return ru_bad;
}

/* ---- ST5 ---------------------------------------------------------------- */

static int st5_how;

static void st5_run(void)
{
	st_perf_on();
	heap_ref(st_stack_string(ST_FIRST));
	printf("ST saved=%d\n", ri_save("103.asd"));
	fflush(stdout);
	if (st5_how == 0)
		vm_exit(0);
	instr_ptr = 0;	/* _vm_error names the instruction at instr_ptr */
	VM_ERROR("snapshot-thread: an error while a snapshot is written");
}

static void st5_read_back(void)
{
	bool loaded = vm_load_image(RU_KEY, "103.asd");
	bool first = loaded && st_has_string(ST_FIRST);
	printf("ST read back: %s, %s\n", loaded ? "loaded" : "not loaded", first ? "the state written" : "not the state written");
	fflush(stdout);
	call_stack_ptr = 0;
	_exit(loaded && first ? 0 : 3);
}

static int st5_case(int how)
{
	ru_bad = 0;
	SP_CHECK(st_state(60000), "no state");
	st5_how = how;
	int st = ru_elsewhere(st5_run);
	int want = how == 0 ? 0 : 1;
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == want && !ru_sanitizer(), "the program ended with status 0x%x, want exit %d", st, want);
	RU_EXPECT(strstr(ru_out, "ST saved=1") && strstr(ru_out, "way=bg"), "not saved in the background");
	RU_EXPECT(strstr(ru_out, "STAGE2_SNAP_WAIT") && strstr(ru_out, "at=exit"), "the exit did not wait for the write");
	RU_EXPECT(strstr(ru_out, "STAGE2_SNAP_BG") && strstr(ru_out, " ok=1"), "the write was not done");
	RU_EXPECT(!ru_file_exists("103.asd.xs4tmp") && ru_file_exists("103.asd"), "no file, or a temporary file left");
	int rst = ru_elsewhere(st5_read_back);
	RU_EXPECT(WIFEXITED(rst) && WEXITSTATUS(rst) == 0 && !ru_sanitizer(), "the file does not read back (status %d)", rst);
	return ru_bad;
}

static int st5a(void) { return st5_case(0); }
static int st5b(void) { return st5_case(1); }

/* ---- ST6 ---------------------------------------------------------------- */

static void st6_run(void)
{
	st_perf_on();
	chmod(sp_dir, 0500);
	printf("ST saved first=%d\n", ri_save("103.asd"));
	vm_wait_image_writes("probe");
	printf("ST waited\n");
	printf("ST saved second=%d\n", ri_save("103.asd"));
	vm_wait_image_writes("probe");
	chmod(sp_dir, 0700);
	fflush(stdout);
}

static int st6(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(100), "no state");
	int st = ru_elsewhere(st6_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the run ended with status %d", st);
	RU_EXPECT(strstr(ru_out, "ST saved first=1"), "the write in the background was not reported written");
	const char *waited = strstr(ru_out, "ST waited");
	const char *failed = strstr(ru_out, "Failed to open save file");
	const char *after = strstr(ru_out, "images are written where they are asked for from now on");
	RU_EXPECT(waited && failed && after && failed < waited && after < waited,
		  "the wait did not log the failure and the change");
	RU_EXPECT(strstr(ru_out, "STAGE2_SNAP_BG") && strstr(ru_out, "out=-1 ok=0"), "no STAGE2_SNAP_BG line with ok=0");
	RU_EXPECT(strstr(ru_out, "ST saved second=0"), "the next write was not reported failed");
	const char *second = waited ? strstr(waited, "STAGE2_SNAP t_ms=") : NULL;
	RU_EXPECT(second && strstr(second, "way=sync") && st_count("way=bg") == 1, "the next write was not written in the call");
	RU_EXPECT(!ru_file_exists("103.asd") && !ru_file_exists("103.asd.xs4tmp"), "a file was left");
	return ru_bad;
}

/* ---- ST7, ST8 ------------------------------------------------------------- */

static const char *st_way_value;
static const char *st_way_file;

static void st_way_run(void)
{
	st_perf_on();
	if (st_way_value)
		setenv("XSYS4_SYNC_SNAPSHOTS", st_way_value, 1);
	else
		unsetenv("XSYS4_SYNC_SNAPSHOTS");
	printf("ST saved=%d\n", ri_save(st_way_file));
	vm_wait_image_writes("probe");
}

/* The way the line gives ("bg", "sync" or "none"). */
static const char *st_way(const char *value, const char *file)
{
	st_way_value = value;
	st_way_file = file;
	int st = ru_elsewhere(st_way_run);
	if (!WIFEXITED(st) || WEXITSTATUS(st) || ru_sanitizer() || !strstr(ru_out, "ST saved=1"))
		return "failed";
	if (strstr(ru_out, "way=bg") && strstr(ru_out, "STAGE2_SNAP_BG"))
		return "bg";
	if (strstr(ru_out, "way=sync"))
		return "sync";
	return "none";
}

static int st7(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(100), "no state");
	const char *values[] = { NULL, "1", "", "0", "yes" };
	const char *want[] = { "bg", "sync", "bg", "bg", "sync" };
	for (int i = 0; i < 5; i++) {
		const char *way = st_way(values[i], "103.asd");
		printf("ST7 XSYS4_SYNC_SNAPSHOTS=%s%s%s: %s\n", values[i] ? "\"" : "", values[i] ? values[i] : "(unset)",
		       values[i] ? "\"" : "", way);
		RU_EXPECT(!strcmp(way, want[i]), "XSYS4_SYNC_SNAPSHOTS %s: %s, want %s", values[i] ? values[i] : "unset", way, want[i]);
	}
	return ru_bad;
}

static int st8(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(100), "no state");
	const char *files[] = { "SaveData01.asd", "104.asd", "1103.asd", "100.asd", "102.asd", "103.ASD" };
	const char *want[] = { "sync", "sync", "sync", "bg", "bg", "bg" };
	for (int i = 0; i < 6; i++) {
		const char *way = st_way(NULL, files[i]);
		printf("ST8 %s: %s\n", files[i], way);
		RU_EXPECT(!strcmp(way, want[i]), "%s: %s, want %s", files[i], way, want[i]);
	}
	return ru_bad;
}

/* ---- ST9, ST10, ST11 ------------------------------------------------------ */

enum st_call { ST_EXIST, ST_DELETE, ST_COPY };

struct st_step {
	enum st_call call;
	const char *a;	/* the file asked about; the destination of a copy */
	const char *b;	/* the source of a copy */
	int answer;	/* the answer wanted */
	bool waits;	/* the call is about the file being written */
	const char *after;	/* after the write is done: "gone" (103.asd is not
				 * there) or the file 103.asd is the same as, or NULL */
};

static const struct st_step *st_steps;
static int st_nr_steps;

static const char *st_call_name(enum st_call call)
{
	return call == ST_EXIST ? "ExistSaveFile" : call == ST_DELETE ? "DeleteSaveFile" : "CopySaveFile";
}

/* Another file in the save folder, not an image. */
static void st_other_file(const char *file)
{
	char path[PATH_MAX];
	ri_path(path, sizeof path, file);
	FILE *fp = fopen(path, "wb");
	if (fp) {
		for (int i = 0; i < 4; i++)
			fputs("another file of the save folder, not an image\n", fp);
		fclose(fp);
	}
}

static void st_steps_run(void)
{
	st_perf_on();
	st_sync(false);
	st_name_fn exist = (st_name_fn)st_system_fn("ExistSaveFile");
	st_name_fn del = (st_name_fn)st_system_fn("DeleteSaveFile");
	st_copy_fn copy = (st_copy_fn)st_system_fn("CopySaveFile");
	if (!exist || !del || !copy) {
		printf("ST no system functions\n");
		_exit(4);
	}
	char path[PATH_MAX];
	ri_path(path, sizeof path, "103.asd");
	for (int i = 0; i < st_nr_steps; i++) {
		const struct st_step *s = &st_steps[i];
		unlink(path);
		printf("ST step %d begin\n", i);
		int saved = ri_save("103.asd");
		struct string *a = make_string(s->a, strlen(s->a));
		bool r;
		if (s->call == ST_EXIST)
			r = exist(a);
		else if (s->call == ST_DELETE)
			r = del(a);
		else {
			struct string *b = make_string(s->b, strlen(s->b));
			r = copy(a, b);
			free_string(b);
		}
		free_string(a);
		printf("ST step %d answer=%d saved=%d\n", i, r, saved);
		vm_wait_image_writes("probe");
		bool after = true;
		if (s->after && !strcmp(s->after, "gone"))
			after = !ru_file_exists("103.asd");
		else if (s->after)
			after = st_same_files("103.asd", s->after);
		printf("ST step %d after=%d\n", i, after);
		printf("ST step %d end\n", i);
	}
	fflush(stdout);
}

/* The output of step i (from its begin line to its end line), in buf. */
static bool st_step_out(int i, char *buf, size_t n)
{
	char begin[64], end[64];
	snprintf(begin, sizeof begin, "ST step %d begin\n", i);
	snprintf(end, sizeof end, "ST step %d end\n", i);
	const char *b = strstr(ru_out, begin), *e = b ? strstr(b, end) : NULL;
	if (!e || (size_t)(e - b) >= n)
		return false;
	memcpy(buf, b, e - b);
	buf[e - b] = 0;
	return true;
}

static int st_steps_case(const struct st_step *steps, int nr)
{
	ru_bad = 0;
	SP_CHECK(st_state(60000), "no state");
	st_other_file("QC.asd");
	st_other_file("other.asd");
	st_steps = steps;
	st_nr_steps = nr;
	int st = ru_elsewhere(st_steps_run);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the run ended with status %d", st);
	static char out[16384];
	for (int i = 0; i < nr; i++) {
		const struct st_step *s = &steps[i];
		char what[128], answer[64], at[64];
		snprintf(what, sizeof what, "%s(%s%s%s)", st_call_name(s->call), s->a, s->b ? ", " : "", s->b ? s->b : "");
		if (!st_step_out(i, out, sizeof out)) {
			RU_EXPECT(false, "step %d %s: no output", i, what);
			continue;
		}
		snprintf(answer, sizeof answer, "ST step %d answer=%d saved=1\n", i, s->answer);
		snprintf(at, sizeof at, "at=%s ", st_call_name(s->call));
		const char *ans = strstr(out, answer);
		const char *done = strstr(out, "STAGE2_SNAP_BG ");
		const char *waited = strstr(out, at);
		bool after = strstr(out, "after=1") != NULL;
		/* the write was finished in the call (before the answer) or after
		 * it, by the test's own wait */
		const char *when = !done || !ans ? "?" : done < ans ? "in the call" : "after the call";
		printf("ST%s step %d %s: answer %s, write finished %s, %s, after=%d\n", s->waits ? " same file" : " other file",
		       i, what, ans ? "right" : "wrong", when, waited ? "a wait line" : "no wait line", after);
		RU_EXPECT(ans, "step %d %s: not the answer %d (or not saved)", i, what, s->answer);
		RU_EXPECT(strstr(out, "way=bg") && done && strstr(done, " ok=1"), "step %d %s: not written in the background", i, what);
		if (s->waits)
			RU_EXPECT(ans && done && done < ans && waited, "step %d %s: did not wait for the write (%s)", i, what, when);
		else
			RU_EXPECT(ans && done && done > ans && !waited, "step %d %s: waited for the write of another file (%s)", i, what, when);
		RU_EXPECT(after, "step %d %s: the file 103.asd is not as the call left it", i, what);
		RU_EXPECT(!ru_file_exists("103.asd.xs4tmp"), "step %d %s: a temporary file was left", i, what);
	}
	return ru_bad;
}

static int st9(void)
{
	static const struct st_step steps[] = {
		{ ST_EXIST, "QC.asd", NULL, 1, false, NULL },	/* the script's order */
		{ ST_EXIST, "missing.asd", NULL, 0, false, NULL },
		{ ST_EXIST, "103.asd", NULL, 1, true, NULL },	/* not there before the write */
		{ ST_EXIST, "103.ASD", NULL, 1, true, NULL },
	};
	return st_steps_case(steps, sizeof steps / sizeof steps[0]);
}

static int st10(void)
{
	static const struct st_step steps[] = {
		{ ST_DELETE, "other.asd", NULL, 1, false, NULL },
		{ ST_DELETE, "103.asd", NULL, 1, true, "gone" },
		{ ST_DELETE, "103.aSd", NULL, 1, true, "gone" },
	};
	st_steps_case(steps, sizeof steps / sizeof steps[0]);
	RU_EXPECT(!ru_file_exists("other.asd") && ru_file_exists("QC.asd"), "the wrong file was deleted");
	return ru_bad;
}

static int st11(void)
{
	static const struct st_step steps[] = {
		{ ST_COPY, "copy1.asd", "QC.asd", 1, false, NULL },
		{ ST_COPY, "copy2.asd", "103.asd", 1, true, NULL },	/* the source */
		{ ST_COPY, "103.asd", "QC.asd", 1, true, "QC.asd" },	/* the destination */
		{ ST_COPY, "copy3.asd", "103.ASD", 1, true, NULL },
		{ ST_COPY, "103.Asd", "QC.asd", 1, true, "QC.asd" },
	};
	st_steps_case(steps, sizeof steps / sizeof steps[0]);
	/* a copy of the file being written is the whole image: the same state
	 * written again in the call */
	st_sync(true);
	bool again = ri_save("again.dat");
	st_sync(false);
	RU_EXPECT(again && st_same_files("copy2.asd", "again.dat") && st_same_files("copy3.asd", "again.dat"),
		  "a copy of 103.asd is not the image");
	RU_EXPECT(st_same_files("copy1.asd", "QC.asd"), "the copy of another file is not the file");
	return ru_bad;
}

static int test_snapshot_thread(void)
{
	sp_setup_dir();
	sp_run("ST1 same bytes both ways", st1);
	sp_run("ST2 read back right after", st2);
	sp_run("ST3 two writes in a row", st3);
	sp_run("ST4 exist, copy, delete right after", st4);
	sp_run("ST5a vm_exit while writing", st5a);
	sp_run("ST5b VM error while writing", st5b);
	sp_run("ST6 save folder not writable", st6);
	sp_run("ST7 XSYS4_SYNC_SNAPSHOTS", st7);
	sp_run("ST8 names", st8);
	sp_run("ST9 exist: another file does not wait, the same file does", st9);
	sp_run("ST10 delete: another file does not wait, the same file does", st10);
	sp_run("ST11 copy: another file does not wait, the same file (source or destination) does", st11);
	sp_remove_dir();
	printf("SNAPSHOT-THREAD summary: %d/%d case(s) failed\n", sp_failed_cases, sp_cases);
	return sp_failed_cases ? 1 : 0;
}

/* ---- snapshot-thread-measure ---------------------------------------------- */

/* About the late map snapshot's mix (253k strings, 129k structs, 103k
 * arrays, 55k delegates; delegates are left out here: strings instead). */
static void st_measure_state(void)
{
	int stype = rf_struct_two_ints();
	char text[64];
	for (int i = 0; i < 308000; i++) {
		snprintf(text, sizeof text, "measure string %d", i);
		ru_string(text);
	}
	for (int i = 0; i < 129000; i++) {
		int s = alloc_struct(stype);
		heap_ref(s);
	}
	for (int i = 0; i < 103000; i++) {
		union vm_value dims = { .i = 3 };
		heap_ref(heap_alloc_page(alloc_array(1, &dims, AIN_ARRAY_INT, -1, false)));
	}
}

static void st_measure_run(void)
{
	st_perf_on();
	alarm(300);	/* longer than ru_elsewhere gives */
	st_measure_state();
	st_other_file("QC.asd");
	st_name_fn exist = (st_name_fn)st_system_fn("ExistSaveFile");
	struct string *other = make_string("QC.asd", 6);
	for (int i = 0; i < 6; i++) {
		st_sync(i % 2 == 0);
		uint64_t t0 = SDL_GetPerformanceCounter();
		int ok = ri_save("103.asd");
		uint64_t t1 = SDL_GetPerformanceCounter();
		/* what the script does next: is the quick save there */
		int there = exist ? exist(other) : -1;
		uint64_t t2 = SDL_GetPerformanceCounter();
		vm_wait_image_writes("probe");
		uint64_t t3 = SDL_GetPerformanceCounter();
		double f = (double)SDL_GetPerformanceFrequency() / 1000.0;
		printf("STM run=%d way=%s saved=%d call_ms=%.1f exist_other=%d exist_ms=%.2f call_and_exist_ms=%.1f call_and_wait_ms=%.1f\n",
		       i, i % 2 == 0 ? "sync" : "bg", ok, (t1 - t0) / f, there, (t2 - t1) / f, (t2 - t0) / f, (t3 - t0) / f);
		fflush(stdout);
	}
	free_string(other);
	st_sync(false);
}

static int stm(void)
{
	ru_bad = 0;
	SP_CHECK(st_state(0), "no state");
	int st = ru_elsewhere(st_measure_run);
	for (const char *l = ru_out; (l = strstr(l, "STAGE2_SNAP")); l++) {
		const char *nl = strchr(l, '\n');
		printf("STM %.*s\n", nl ? (int)(nl - l) : (int)strlen(l), l);
		if (!nl)
			break;
		l = nl;
	}
	for (const char *l = ru_out; (l = strstr(l, "STM run=")); l++) {
		const char *nl = strchr(l, '\n');
		printf("%.*s\n", nl ? (int)(nl - l) : (int)strlen(l), l);
		if (!nl)
			break;
		l = nl;
	}
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(), "the run ended with status %d", st);
	return ru_bad;
}

static int test_snapshot_thread_measure(void)
{
	sp_setup_dir();
	sp_run("STM half a million pages, both ways", stm);
	sp_remove_dir();
	printf("SNAPSHOT-THREAD-MEASURE summary: %d/%d case(s) failed\n", sp_failed_cases, sp_cases);
	return sp_failed_cases ? 1 : 0;
}
