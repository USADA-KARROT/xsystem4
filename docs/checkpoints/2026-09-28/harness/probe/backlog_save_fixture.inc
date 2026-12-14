/* backlog-save: AnteaterADVLogList.Save and Load (v14, wrap<array<int>>).
 * The scripts save the backlog before each resume image and with each save
 * file, and load it after a resume image is read (a false is reported with
 * system.Error) and when a save is loaded. The format is the port's own:
 *   magic 'XALG', version 1, number of words, FNV-1a checksum of the bytes
 *   of the words after it, then the backlog.
 * What is checked here is the behaviour: what Save wrote, Load gives back
 * (every page, line, voice and the enabled flag, as the raw and the v14
 * getters see them); Load of an array with no elements gives true and
 * changes nothing; Load of anything else that is not a whole save gives
 * false and changes nothing; Save gives true even for an argument that is
 * not an array.
 *
 * Cases (each in its own fork):
 *   BS1  round trip through an array slot that has a page (a struct member
 *        after X_A_INIT 0): lines of 0 to 9 bytes, GBK and SJIS bytes, an
 *        empty line, legacy voice numbers, voices with filters, the log
 *        disabled when saved.
 *   BS2  round trip through a local array slot with no page yet.
 *   BS3  round trip through a one-slot wrap box; a second Save keeps the
 *        box's inner slot and the number of live slots.
 *   BS4  Load of an array with no elements, of a slot with no page and of
 *        a wrap box that holds nothing: true, the backlog as it was.
 *   BS5  foreign data (eight ints, the legacy 'ADL' layout): false, unchanged.
 *   BS6  a save cut short (as it is, and with the length and checksum made
 *        to match the shorter array): false, unchanged; one extra word
 *        (made to match): false, unchanged.
 *   BS7  counts past the limits: the length word past the array, the number
 *        of pages past the buffer (1001), the lines of a page past 10000, a
 *        string longer than the array (all made to match otherwise): false,
 *        unchanged.
 *   BS8  one payload bit flipped, the checksum left: false, unchanged; the
 *        version word changed: false, unchanged.
 *   BS9  a full ring that has wrapped (1005 pages added): round trip, and
 *        the next page drops the same oldest page as without the round trip.
 *   BS10 an empty backlog (after Clear) saved, then loaded over pages: the
 *        backlog is empty again (0 pages).
 *   BS11 Save with an argument that is not an array (0, a string slot):
 *        true; Load with it: false, unchanged.
 *   BS12 size: a full buffer of 1000 pages of three 90-byte lines and one
 *        voice each round trips; the number of words is printed with the
 *        time Save and Load took (sanitizer build, for scale only).
 */
int ADVLogList_GetNumofADVLog(void);
int ADVLogList_GetNumofADVLogText(int nADVLog);
void ADVLogList_GetADVLogText(int nADVLog, int nText, struct string **text);
int ADVLogList_GetNumofADVLogVoice(int nADVLog);
int ADVLogList_GetADVLogVoice(int nADVLog, int Index);
void ADVLogList_AddVoice(int nVoiceNumber);

static int bs_failures;
#define BS_CHECK(c, ...) do { if (!(c)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); bs_failures++; } } while (0)

static union vm_value bs_log(const char *fn, int n, const union vm_value *v)
{
	return bu_call("AnteaterADVLogList", fn, n, 0, n, v);
}
static bool bs_save(int slot) { return bs_log("Save", 1, (union vm_value[]){ BU_I(slot) }).i; }
static bool bs_load(int slot) { return bs_log("Load", 1, (union vm_value[]){ BU_I(slot) }).i; }
static void bs_text(const char *t) { bs_log("AddText", 2, (union vm_value[]){ BU_I(sf_str(t, -1)), BU_I(sf_str("", 0)) }); }
static void bs_line(void) { bs_log("AddNewLine", 0, NULL); }
static void bs_page(void) { bs_log("AddNewPage", 0, NULL); }
static void bs_voice(const char *name, const char *filter)
{
	bs_log("AddVoice", 2, (union vm_value[]){ BU_I(sf_str(name, -1)), BU_I(sf_str(filter, -1)) });
}
static void bs_enable(bool on) { bs_log("SetEnable", 1, (union vm_value[]){ BU_I(on) }); }
static void bs_clear(void) { bs_log("Clear", 0, NULL); }

/* Everything a reader of the backlog can see, as text. A backlog the v14
 * count gives 0 for and that has one raw page is left untouched (reading
 * its page would make one). */
static char *bs_dump(void)
{
	char *buf = NULL;
	size_t len = 0;
	FILE *f = open_memstream(&buf, &len);
	int v14 = bs_log("GetNumofADVLog", 0, NULL).i;
	int raw = ADVLogList_GetNumofADVLog();
	fprintf(f, "enabled=%d v14pages=%d raw=%d\n", (int)bs_log("IsEnable", 0, NULL).i, v14, raw);
	if (!(v14 == 0 && raw == 1)) {
		for (int p = 0; p < raw; p++) {
			int lines = ADVLogList_GetNumofADVLogText(p);
			int v14lines = bs_log("GetNumofADVLogText", 1, (union vm_value[]){ BU_I(p) }).i;
			fprintf(f, "page %d lines=%d v14lines=%d\n", p, lines, v14lines);
			for (int l = 0; l < lines; l++) {
				struct string *s = NULL;
				ADVLogList_GetADVLogText(p, l, &s);
				fprintf(f, " [%d:", s->size);
				fwrite(s->text, 1, s->size, f);
				fprintf(f, "]\n");
				free_string(s);
			}
			int nv = ADVLogList_GetNumofADVLogVoice(p);
			fprintf(f, " numbers=%d:", nv);
			for (int i = 0; i < nv; i++)
				fprintf(f, " %d", ADVLogList_GetADVLogVoice(p, i));
			int nn = bs_log("GetNumofADVLogVoice", 1, (union vm_value[]){ BU_I(p) }).i;
			fprintf(f, "\n voices=%d:", nn);
			for (int i = 0; i < nn; i++) {
				int v = bs_log("GetADVLogVoice", 2, (union vm_value[]){ BU_I(p), BU_I(i) }).i;
				int fl = bs_log("GetADVLogVoiceFilter", 2, (union vm_value[]){ BU_I(p), BU_I(i) }).i;
				fprintf(f, " (%s|%s)", bu_str(v), bu_str(fl));
			}
			fprintf(f, "\n");
		}
	}
	fclose(f);
	return buf;
}

static void bs_fill(void)
{
	bs_clear();
	bs_enable(true);
	bs_text("a");
	bs_line();
	bs_text("ab");
	bs_line();
	bs_line();	/* an empty line between */
	bs_text("abc");
	bs_voice("v001", "");
	bs_page();
	bs_text("abcd");
	bs_line();
	bs_text("abcde");
	bs_line();
	bs_text("\xb7\x4e\xee\x90\x84\x65");	/* GBK bytes */
	bs_voice("v002", "filterA");
	bs_voice("v003", "filterB");
	ADVLogList_AddVoice(17);
	ADVLogList_AddVoice(-3);
	bs_page();
	bs_text("\x93\xfa\x96\x7b\x8c\xea\x81\x40x");	/* SJIS bytes and one more */
	bs_line();
	bs_text("123456789");
	bs_page();	/* AddNewPage after a page with text: an empty last page */
}

static int bs_array(bool with_page, int n)
{
	int slot = heap_alloc_slot(VM_PAGE);
	union vm_value dim = { .i = n };
	heap_set_page(slot, with_page ? alloc_array(1, &dim, AIN_ARRAY_INT, 0, false) : NULL);
	return slot;
}

static void bs_set(int slot, const int *w, int n)
{
	struct page *old = heap[slot].page;
	union vm_value dim = { .i = n };
	struct page *p = alloc_array(1, &dim, AIN_ARRAY_INT, 0, false);
	for (int i = 0; i < n; i++)
		p->values[i].i = w[i];
	heap_set_page(slot, p);
	if (old) {
		delete_page_vars(old);
		free_page(old);
	}
}

/* A copy of the slot's array (n words). */
static int *bs_get(int slot, int *n)
{
	struct page *p = heap[slot].page;
	*n = p ? p->nr_vars : 0;
	int *w = xcalloc(*n + 4, sizeof(int));
	for (int i = 0; i < *n; i++)
		w[i] = p->values[i].i;
	return w;
}

/* The length and checksum made to match the words, as the format says. */
static void bs_sign(int *w, int n)
{
	uint32_t h = 2166136261u;
	for (int i = 4; i < n; i++)
		for (int b = 0; b < 4; b++) {
			h ^= ((uint32_t)w[i] >> (b * 8)) & 0xff;
			h *= 16777619u;
		}
	w[2] = n;
	w[3] = (int)h;
}

/* Load of these words gives false and leaves the backlog as it was. */
static void bs_rejected(const char *what, const int *w, int n)
{
	bs_fill();
	char *before = bs_dump();
	int slot = bs_array(true, 0);
	bs_set(slot, w, n);
	bool r = bs_load(slot);
	char *after = bs_dump();
	BS_CHECK(!r, "%s: Load gave true", what);
	BS_CHECK(!strcmp(before, after), "%s: the backlog changed:\n%s---\n%s", what, before, after);
	free(before);
	free(after);
}

static void bs_roundtrip(const char *what, int slot, int arg)
{
	char *before = bs_dump();
	BS_CHECK(bs_save(arg), "%s: Save gave false", what);
	bs_clear();
	bs_enable(true);
	bs_text("something else");
	char *mid = bs_dump();
	BS_CHECK(strcmp(before, mid), "%s: the test did not change the backlog", what);
	BS_CHECK(bs_load(arg), "%s: Load gave false", what);
	char *after = bs_dump();
	BS_CHECK(!strcmp(before, after), "%s: not the same after the round trip:\n%s---\n%s", what, before, after);
	(void)slot;
	free(before);
	free(mid);
	free(after);
}

static void bs1(void)
{
	bs_fill();
	bs_enable(false);
	int slot = bs_array(true, 0);
	char *d = bs_dump();
	BS_CHECK(strstr(d, "enabled=0") && strstr(d, "raw=4") && strstr(d, "voices=2: (v002|filterA) (v003|filterB)")
		 && strstr(d, "numbers=2: 17 -3") && strstr(d, "[0:]"), "the backlog was not made as meant:\n%s", d);
	free(d);
	bs_roundtrip("BS1", slot, slot);
	BS_CHECK(!bs_log("IsEnable", 0, NULL).i, "the enabled flag did not come back");
	int n;
	int *w = bs_get(slot, &n);
	BS_CHECK(n > 6 && w[0] == 0x474c4158 && w[1] == 1 && w[2] == n, "the header is %08x %d %d (n=%d)", w[0], w[1], w[2], n);
	printf("BS1 round trip through an array with a page: %d words; %s\n", n, bs_failures ? "FAIL" : "ok");
	free(w);
}

static void bs2(void)
{
	bs_fill();
	int slot = bs_array(false, 0);
	bs_roundtrip("BS2", slot, slot);
	BS_CHECK(heap[slot].page && heap[slot].page->type == ARRAY_PAGE, "the slot has no array after Save");
	printf("BS2 round trip through a local array with no page: %s\n", bs_failures ? "FAIL" : "ok");
}

static void bs3(void)
{
	bs_fill();
	int box = variable_initval(AIN_WRAP).i;
	heap_ref(box);
	bs_roundtrip("BS3", box, box);
	int inner = heap[box].page->values[0].i;
	BS_CHECK(inner > 0 && heap[inner].page && heap[inner].page->nr_vars > 4, "the box holds no save (inner %d)", inner);
	size_t live = live_slots();
	BS_CHECK(bs_save(box), "a second Save into the box gave false");
	BS_CHECK(heap[box].page->values[0].i == inner && live_slots() == live,
		 "the second Save: inner %d (was %d), live %zu (was %zu)", heap[box].page->values[0].i, inner, live_slots(), live);
	printf("BS3 round trip through a wrap box: %s\n", bs_failures ? "FAIL" : "ok");
}

static void bs4(void)
{
	bs_fill();
	char *before = bs_dump();
	int a = bs_array(true, 0), b = bs_array(false, 0);
	BS_CHECK(bs_load(a), "Load of an array with no elements gave false");
	BS_CHECK(bs_load(b), "Load of a slot with no page gave false");
	int box = variable_initval(AIN_WRAP).i;
	heap_ref(box);
	BS_CHECK(bs_load(box), "Load of a box that holds nothing gave false");
	char *after = bs_dump();
	BS_CHECK(!strcmp(before, after), "the backlog changed:\n%s---\n%s", before, after);
	printf("BS4 an empty array loads nothing: %s\n", bs_failures ? "FAIL" : "ok");
	free(before);
	free(after);
}

static void bs5(void)
{
	int junk[8];
	for (int i = 0; i < 8; i++)
		junk[i] = 'X' + i;
	bs_rejected("BS5 eight ints", junk, 8);
	int adl[] = { 'A', 'D', 'L', 0, 0, 1, 1, 1, 'a', 0, 1 };
	bs_rejected("BS5 the legacy ADL layout", adl, sizeof(adl) / sizeof(adl[0]));
	printf("BS5 foreign data: %s\n", bs_failures ? "FAIL" : "ok");
}

static int *bs_saved(int *n)
{
	bs_fill();
	int slot = bs_array(true, 0);
	BS_CHECK(bs_save(slot), "Save gave false");
	return bs_get(slot, n);
}

static void bs6(void)
{
	int n;
	int *w = bs_saved(&n);
	bs_rejected("BS6 one word short", w, n - 1);
	bs_rejected("BS6 half", w, n / 2);
	int *c = xcalloc(n + 1, sizeof(int));
	memcpy(c, w, n * sizeof(int));
	bs_sign(c, n - 1);
	bs_rejected("BS6 one word short, length and checksum matching", c, n - 1);
	memcpy(c, w, n * sizeof(int));
	bs_sign(c, n / 2);
	bs_rejected("BS6 half, length and checksum matching", c, n / 2);
	memcpy(c, w, n * sizeof(int));
	c[n] = 0;
	bs_sign(c, n + 1);
	bs_rejected("BS6 one word more, length and checksum matching", c, n + 1);
	/* the sign helper itself: the saved words signed again are the same */
	memcpy(c, w, n * sizeof(int));
	bs_sign(c, n);
	BS_CHECK(!memcmp(c, w, n * sizeof(int)), "signing the saved words again changed them (the test's checksum differs)");
	printf("BS6 a save cut short: %s\n", bs_failures ? "FAIL" : "ok");
	free(w);
	free(c);
}

static void bs7(void)
{
	int n;
	int *w = bs_saved(&n);
	int *c = xcalloc(n + 1, sizeof(int));
	memcpy(c, w, n * sizeof(int));
	c[2] = 1 << 25;
	bs_rejected("BS7 the length word past the array", c, n);
	/* words: 4 enabled, 5 pages, 6 lines of the first page, 7 length of its first line */
	memcpy(c, w, n * sizeof(int));
	c[5] = 1001;
	bs_sign(c, n);
	bs_rejected("BS7 1001 pages", c, n);
	memcpy(c, w, n * sizeof(int));
	c[6] = 10001;
	bs_sign(c, n);
	bs_rejected("BS7 10001 lines", c, n);
	memcpy(c, w, n * sizeof(int));
	c[7] = 4 * n;
	bs_sign(c, n);
	bs_rejected("BS7 a string longer than the array", c, n);
	memcpy(c, w, n * sizeof(int));
	c[7] = -1;
	bs_sign(c, n);
	bs_rejected("BS7 a negative string length", c, n);
	memcpy(c, w, n * sizeof(int));
	c[4] = 2;
	bs_sign(c, n);
	bs_rejected("BS7 an enabled flag of 2", c, n);
	printf("BS7 counts past the limits: %s\n", bs_failures ? "FAIL" : "ok");
	free(w);
	free(c);
}

static void bs8(void)
{
	int n;
	int *w = bs_saved(&n);
	int *c = xcalloc(n + 1, sizeof(int));
	memcpy(c, w, n * sizeof(int));
	c[n - 1] ^= 1 << 8;
	bs_rejected("BS8 one bit flipped", c, n);
	memcpy(c, w, n * sizeof(int));
	c[1] = 2;
	bs_rejected("BS8 version 2", c, n);
	printf("BS8 checksum and version: %s\n", bs_failures ? "FAIL" : "ok");
	free(w);
	free(c);
}

static void bs9(void)
{
	bs_clear();
	bs_enable(true);
	char t[32];
	for (int i = 0; i < 1005; i++) {
		snprintf(t, sizeof(t), "page %d", i);
		bs_text(t);
		if (i % 7 == 0)
			bs_voice("v", "f");
		bs_page();
	}
	char *d = bs_dump();
	BS_CHECK(strstr(d, "raw=1000") && strstr(d, "[6:page 6]") && !strstr(d, "[6:page 5]"),
		 "the ring did not wrap as meant");
	free(d);
	int slot = bs_array(true, 0);
	bs_roundtrip("BS9", slot, slot);
	/* the next page drops the same oldest page */
	bs_text("last");
	bs_page();
	char *loaded = bs_dump();
	bs_clear();
	bs_enable(true);
	for (int i = 0; i < 1005; i++) {
		snprintf(t, sizeof(t), "page %d", i);
		bs_text(t);
		if (i % 7 == 0)
			bs_voice("v", "f");
		bs_page();
	}
	bs_text("last");
	bs_page();
	char *direct = bs_dump();
	BS_CHECK(!strcmp(loaded, direct), "after one more page the loaded backlog differs");
	int n;
	int *w = bs_get(slot, &n);
	printf("BS9 a wrapped ring: %d words for 1000 pages; %s\n", n, bs_failures ? "FAIL" : "ok");
	free(w);
	free(loaded);
	free(direct);
}

static void bs10(void)
{
	bs_clear();
	char *empty = bs_dump();
	int slot = bs_array(true, 0);
	BS_CHECK(bs_save(slot), "Save of an empty backlog gave false");
	bs_fill();
	BS_CHECK(bs_load(slot), "Load of an empty backlog gave false");
	char *after = bs_dump();
	BS_CHECK(!strcmp(empty, after) && bs_log("GetNumofADVLog", 0, NULL).i == 0,
		 "the backlog is not empty again:\n%s---\n%s", empty, after);
	printf("BS10 an empty backlog: %s\n", bs_failures ? "FAIL" : "ok");
	free(empty);
	free(after);
}

static void bs11(void)
{
	bs_fill();
	char *before = bs_dump();
	int s = sf_str("x", -1);
	BS_CHECK(bs_save(0), "Save(0) gave false");
	BS_CHECK(bs_save(s), "Save(a string) gave false");
	BS_CHECK(!bs_load(0), "Load(0) gave true");
	BS_CHECK(!bs_load(s), "Load(a string) gave true");
	char *after = bs_dump();
	BS_CHECK(!strcmp(before, after), "the backlog changed");
	printf("BS11 an argument that is not an array: %s\n", bs_failures ? "FAIL" : "ok");
	free(before);
	free(after);
}

static double bs_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void bs12(void)
{
	bs_clear();
	bs_enable(true);
	char line[91];
	for (int p = 0; p < 1001; p++) {
		for (int l = 0; l < 3; l++) {
			for (int i = 0; i < 90; i++)
				line[i] = (i % 2) ? (char)(0xa1 + (p + l + i) % 90) : (char)(0xb0 + (p + i) % 40);
			line[90] = 0;
			if (l)
				bs_line();
			bs_text(line);
		}
		bs_voice("v_00001_0001", "");
		bs_page();
	}
	int slot = bs_array(true, 0);
	double t0 = bs_ms();
	BS_CHECK(bs_save(slot), "Save gave false");
	double t1 = bs_ms();
	int n = heap[slot].page ? heap[slot].page->nr_vars : 0;
	bs_roundtrip("BS12", slot, slot);
	bs_clear();
	double t2 = bs_ms();
	BS_CHECK(bs_load(slot), "Load gave false");
	double t3 = bs_ms();
	printf("BS12 a full buffer: words=%d (%d bytes) save ms=%.1f load ms=%.1f; %s\n", n, n * 4, t1 - t0, t3 - t2,
	       bs_failures ? "FAIL" : "ok");
}

static int bs_fork(const char *name, void (*fn)(void))
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		bs_failures = 0;
		alarm(120);
		fn();
		fflush(stdout);
		_exit(bs_failures ? 1 : 0);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	if (!ok)
		printf("%s FAILED (%s %d)\n", name, WIFEXITED(status) ? "exit" : "signal",
		       WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
	return ok ? 0 : 1;
}

/* The probe links the libraries without their _PreLink. Run the backlog's,
 * which puts the v14 Save and Load (a wrap<array<int>> argument) in its
 * table, and bind the linked functions to them, as the engine's start does. */
static void bs_prelink(void)
{
	extern struct static_library lib_AnteaterADVEngine;
	int lib = bu_lib("AnteaterADVLogList");
	for (int i = 0; lib_AnteaterADVEngine.functions[i].name; i++)
		if (!strcmp(lib_AnteaterADVEngine.functions[i].name, "_PreLink"))
			((void (*)(void))lib_AnteaterADVEngine.functions[i].fun)();
	for (int f = 0; f < ain->libraries[lib].nr_functions; f++)
		for (int i = 0; lib_AnteaterADVEngine.functions[i].name; i++)
			if (!strcmp(lib_AnteaterADVEngine.functions[i].name, ain->libraries[lib].functions[f].name)) {
				libraries[lib][f].fun = lib_AnteaterADVEngine.functions[i].fun;
				break;
			}
}

static int test_backlog_save(void)
{
	bs_prelink();
	static const struct { const char *name; void (*fn)(void); } cases[] = {
		{ "BS1", bs1 }, { "BS2", bs2 }, { "BS3", bs3 }, { "BS4", bs4 }, { "BS5", bs5 }, { "BS6", bs6 },
		{ "BS7", bs7 }, { "BS8", bs8 }, { "BS9", bs9 }, { "BS10", bs10 }, { "BS11", bs11 }, { "BS12", bs12 },
	};
	int failed = 0, n = sizeof(cases) / sizeof(cases[0]);
	for (int i = 0; i < n; i++)
		failed += bs_fork(cases[i].name, cases[i].fn);
	printf("BACKLOG-SAVE %s: %d of %d cases failed\n", failed ? "FAIL" : "PASS", failed, n);
	return failed ? 1 : 0;
}
