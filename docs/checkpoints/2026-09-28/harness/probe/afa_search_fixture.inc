/*
 * afa-search: AFAFactory's title searches (GetSearchTitleList,
 * GetPrefixSearchTitleList, GetSuffixSearchTitleList).
 *
 * The scripts ask whether a piece of music is there (Music@Exists) with a
 * prefix search in the sound archive (archive type 5); the debug lists ask
 * for every title with an empty search. A title is a member's name without
 * its extension. Characters are compared as the string functions read them
 * (a lead byte and its trail byte are one character, by the GBK or the SJIS
 * rule that is active), ASCII letters without case and '/' as a backslash.
 * The titles replace the elements of the caller's array, in archive order.
 *
 * AS1 no archive is open: every search is an empty list
 * AS2 prefix: the titles that start with it and no others; a full-width
 *     slash is not a half-width one; '/' and a backslash are the same; an
 *     extension is not part of a title
 * AS3 the empty search: every title, in archive order, for all three
 * AS4 contains and suffix
 * AS5 non-ASCII titles by both rules: a trail byte in 'a'..'z' is not folded
 *     by the GBK rule (its lead byte is not one by the SJIS rule); a byte
 *     sequence across a character boundary matches only by the SJIS rule
 * AS6 an archive type the scripts do not open here (2), types without an
 *     archive (0, 8) and a negative one: empty lists
 * AS7 an argument that is not a string array is left alone; repeated
 *     calls leave no slots behind
 * AS8 Music@Exists through the real bytecode (the sound searcher): true
 *     for a title prefix that is there, false for one that is not
 *
 * Everything goes through the AIN's own afa::detail::Get*SearchTitleList
 * (CALLHLL with the local array X_A_INIT 0 made), except AS7's direct
 * calls. Data: a synthetic sound archive with neutral names, written into
 * a fresh mkdtemp directory under $XS4_SAVE_TMP or $TMPDIR (refused inside
 * XS4_SRC or XS4_MASTER_GAME) and removed at the end.
 *
 * Exit 0: every check passed; 1: a check failed; 2: the environment (the
 * AIN lacks a function, the data directory cannot be made).
 */

static int as_failures;
#define AS_CHECK(c, ...) do { if (!(c)) { as_failures++; printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } } while (0)

#define AS_FS "\xa3\xaf"		/* full-width slash (GBK) */
#define AS_SE "\xd2\xf4\xd0\xa7"	/* a two-character GBK word */
#define AS_DB "\xbd\x6d"		/* a GBK character whose trail byte is 'm' */

static const char *const as_names[] = {
	"Area" AS_FS "Field.ogg",
	"Area" AS_FS "FieldB.ogg",
	"Area" AS_FS "Town.ogg",
	"area" AS_FS "cave.wav",
	"Se/Click.ogg",
	AS_SE AS_FS "Field.ogg",
	AS_DB "X.ogg",
	"NoExt",
	"Field.Mid.ogg",
};
/* The titles, in the same order. */
static const char *const as_titles[] = {
	"Area" AS_FS "Field",
	"Area" AS_FS "FieldB",
	"Area" AS_FS "Town",
	"area" AS_FS "cave",
	"Se/Click",
	AS_SE AS_FS "Field",
	AS_DB "X",
	"NoExt",
	"Field.Mid",
};
#define AS_N ((int)(sizeof(as_names) / sizeof(as_names[0])))

static char as_dir[PATH_MAX];

static int as_rm(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st; (void)flag; (void)ftw;
	return remove(path);
}

static bool as_inside(const char *path, const char *root)
{
	size_t n = root ? strlen(root) : 0;
	return n && !strncmp(path, root, n) && (path[n] == '/' || path[n] == '\0');
}

static bool as_make_data(void)
{
	const char *base = getenv("XS4_SAVE_TMP");
	if (!base || !*base)
		base = getenv("TMPDIR");
	if (!base || !*base)
		base = "/tmp";
	snprintf(as_dir, sizeof as_dir, "%s/xs4-afa-search-XXXXXX", base);
	if (!mkdtemp(as_dir))
		return false;
	if (as_inside(as_dir, getenv("XS4_SRC")) || as_inside(as_dir, getenv("XS4_MASTER_GAME"))) {
		rmdir(as_dir);
		as_dir[0] = '\0';
		return false;
	}
	struct sg_member m[AS_N];
	for (int i = 0; i < AS_N; i++) {
		m[i].name = as_names[i];
		m[i].data = (struct sg_buf){0};
		sgb_u32(&m[i].data, 0x1000 + i);
	}
	struct sg_buf afa = {0};
	sga_file(&afa, m, AS_N);
	bool ok = sg_write(as_dir, "afprobeSound.afa", &afa);
	free(afa.p);
	for (int i = 0; i < AS_N; i++)
		free(m[i].data.p);
	return ok;
}

static void as_remove_data(void)
{
	if (as_dir[0] && strstr(as_dir, "/xs4-afa-search-"))
		nftw(as_dir, as_rm, 16, FTW_DEPTH | FTW_PHYS);
}

static const char *as_fn_name(int how)
{
	return how == 0 ? "afa::detail::GetSearchTitleList"
		: how == 1 ? "afa::detail::GetPrefixSearchTitleList"
		: "afa::detail::GetSuffixSearchTitleList";
}

/* The AIN's afa::detail function: its result as a list of indexes into
 * as_titles (-1 for a title that is not one of them); the count, or -1 when
 * the result is not a string array. */
static int as_search(int how, int type, const char *needle, int *got, int max)
{
	int arg = sf_str(needle, -1);
	int args[2] = { type, arg };
	union vm_value r[2] = {{ .i = -1 }, { .i = -1 }};
	int n = da_callfunc(da_fn(as_fn_name(how)), 2, args, r);
	int arr = n == 1 ? r[0].i : -1;
	int count = -1;
	if (arr > 0 && heap_index_valid(arr) && heap[arr].type == VM_PAGE) {
		struct page *p = heap[arr].page;
		if (!p) {
			count = 0;
		} else if (p->type == ARRAY_PAGE && p->a_type == AIN_ARRAY_STRING) {
			count = p->nr_vars;
			for (int i = 0; i < count && i < max; i++) {
				int v = p->values[i].i;
				got[i] = -1;
				if (v <= 0 || !heap_index_valid(v) || heap[v].type != VM_STRING || !heap[v].s)
					continue;
				for (int k = 0; k < AS_N; k++)
					if (!strcmp(heap[v].s->text, as_titles[k]) && heap[v].s->size == (int)strlen(as_titles[k]))
						got[i] = k;
			}
		}
	}
	if (arr > 0 && heap_index_valid(arr))
		heap_unref(arr);
	AS_CHECK(HEAP_REF(arg) == 1, "%s: the search string has %d reference(s), want 1", as_fn_name(how), HEAP_REF(arg));
	heap_unref(arg);
	return count;
}

static void as_show(const int *got, int n)
{
	printf("    got:");
	for (int i = 0; i < n && i < 16; i++)
		printf(" %d", got[i]);
	printf("\n");
}

/* want: indexes into as_titles, in archive order. */
static void as_expect(const char *tag, int how, int type, const char *needle, const int *want, int nwant)
{
	int got[32];
	int n = as_search(how, type, needle, got, 32);
	bool ok = n == nwant;
	for (int i = 0; ok && i < n; i++)
		ok = got[i] == want[i];
	AS_CHECK(ok, "%s: %s(%d, \"%s\"): %d title(s), want %d", tag, as_fn_name(how) + 13, type, needle, n, nwant);
	if (!ok && n > 0)
		as_show(got, n);
}
#define AS_W(...) (const int[]){ __VA_ARGS__ }, (int)(sizeof((const int[]){ __VA_ARGS__ }) / sizeof(int))
#define AS_NONE (const int *)NULL, 0

static void (*as_direct(const char *name))(int, struct string *, int)
{
	extern struct static_library lib_AFAFactory;
	for (int i = 0; lib_AFAFactory.functions[i].name; i++)
		if (!strcmp(lib_AFAFactory.functions[i].name, name))
			return (void (*)(int, struct string *, int))lib_AFAFactory.functions[i].fun;
	return NULL;
}

/* Music@Exists(id) on a fresh Music object; -1 when it did not return a bool. */
static int as_music_exists(const char *id)
{
	int fno = da_fn("Music@Exists");
	int st = ain_get_struct(ain, (char *)"Music");
	if (st < 0) {
		printf("AFA-SEARCH struct Music not declared\n");
		exit(2);
	}
	int obj = alloc_struct(st);
	int arg = sf_str(id, -1);
	int sp = stack_ptr;
	/* as vm_call does for a method, with the argument above the object
	 * (CALLMETHOD's order); the caller keeps its references */
	size_t ip = instr_ptr;
	unsigned long long limit = vm_call_insn_limit;
	vm_call_insn_limit = 0;
	stack_push(obj);
	stack_push(arg);
	function_call_args_borrowed = true;
	method_call(fno, VM_RETURN);
	function_call_args_borrowed = false;
	vm_execute();
	vm_call_insn_limit = limit;
	instr_ptr = ip;
	int n = stack_ptr - sp;
	int r = n >= 1 ? stack[stack_ptr - 1].i : -1;
	stack_ptr = sp;
	heap_unref(arg);
	heap_unref(obj);
	return n >= 1 ? r : -1;
}

static int test_afa_search(void)
{
	sys4_set_string_charset(SYS4_CHARSET_GBK);

	/* AS1: before any archive is open */
	for (int how = 0; how < 3; how++) {
		as_expect("AS1", how, 5, "", AS_NONE);
		as_expect("AS1", how, 5, "Area", AS_NONE);
	}
	printf("  AS1 no archive open: empty lists\n");

	if (!as_make_data()) {
		printf("AFA-SEARCH cannot make the data directory\n");
		as_remove_data();
		return 2;
	}
	config.game_dir = strdup(as_dir);
	config.ain_filename = strdup("afprobe.ain");
	asset_manager_init();

	/* AS2: prefix */
	as_expect("AS2", 1, 5, "Area" AS_FS, AS_W(0, 1, 2, 3));
	as_expect("AS2", 1, 5, "AREA" AS_FS "field", AS_W(0, 1));
	as_expect("AS2", 1, 5, "Area" AS_FS "Field", AS_W(0, 1));
	as_expect("AS2", 1, 5, "Area" AS_FS "FieldB", AS_W(1));
	as_expect("AS2", 1, 5, "Area/", AS_NONE);
	as_expect("AS2", 1, 5, "Se\\", AS_W(4));
	as_expect("AS2", 1, 5, "Area" AS_FS "Field.ogg", AS_NONE);
	as_expect("AS2", 1, 5, "Nothing", AS_NONE);
	as_expect("AS2", 1, 5, "Area" AS_FS "Field" "Longer", AS_NONE);
	printf("  AS2 prefix search\n");

	/* AS3: the empty search */
	for (int how = 0; how < 3; how++)
		as_expect("AS3", how, 5, "", AS_W(0, 1, 2, 3, 4, 5, 6, 7, 8));
	printf("  AS3 empty search: every title\n");

	/* AS4: contains and suffix */
	as_expect("AS4", 0, 5, "Field", AS_W(0, 1, 5, 8));
	as_expect("AS4", 0, 5, "ield.M", AS_W(8));
	as_expect("AS4", 0, 5, "ogg", AS_NONE);
	as_expect("AS4", 0, 5, "CLICK", AS_W(4));
	as_expect("AS4", 2, 5, "Field", AS_W(0, 5));
	as_expect("AS4", 2, 5, AS_FS "field", AS_W(0, 5));
	as_expect("AS4", 2, 5, "Ext", AS_W(7));
	as_expect("AS4", 2, 5, "Mid", AS_W(8));
	as_expect("AS4", 2, 5, ".ogg", AS_NONE);
	as_expect("AS4", 2, 5, "Field" "B", AS_W(1));
	printf("  AS4 contains and suffix search\n");

	/* AS5: non-ASCII titles, both rules */
	as_expect("AS5 GBK", 1, 5, AS_SE, AS_W(5));
	as_expect("AS5 GBK", 0, 5, AS_FS, AS_W(0, 1, 2, 3, 5));
	as_expect("AS5 GBK", 1, 5, AS_DB, AS_W(6));
	as_expect("AS5 GBK", 1, 5, "\xbd\x4d", AS_NONE);
	as_expect("AS5 GBK", 0, 5, "\xaf" "F", AS_NONE);
	sys4_set_string_charset(SYS4_CHARSET_SJIS);
	as_expect("AS5 SJIS", 1, 5, AS_SE, AS_W(5));
	as_expect("AS5 SJIS", 1, 5, AS_DB, AS_W(6));
	as_expect("AS5 SJIS", 1, 5, "\xbd\x4d", AS_W(6));
	as_expect("AS5 SJIS", 0, 5, "\xaf" "F", AS_W(0, 1, 5));
	sys4_set_string_charset(SYS4_CHARSET_GBK);
	printf("  AS5 non-ASCII titles by the GBK and the SJIS rule\n");

	/* AS6: other types */
	for (int how = 0; how < 3; how++) {
		as_expect("AS6", how, 2, "", AS_NONE);
		as_expect("AS6", how, 0, "", AS_NONE);
		as_expect("AS6", how, 8, "", AS_NONE);
		as_expect("AS6", how, -1, "Area", AS_NONE);
	}
	printf("  AS6 other archive types: empty lists\n");

	/* AS7: arguments that are not a string array; no slots left behind */
	{
		void (*fn)(int, struct string *, int) = as_direct("GetPrefixSearchTitleList");
		AS_CHECK(fn != NULL, "AS7: GetPrefixSearchTitleList is not implemented");
		if (fn) {
			struct string *needle = make_string("Area", 4);
			int s = sf_str("keep", -1);
			int ints = heap_alloc_page(alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, 1));
			heap[ints].page->array.rank = 1;
			heap[ints].page->values[0].i = 7;
			size_t before = live_slots();
			fn(5, needle, 0);
			fn(5, needle, -1);
			fn(5, needle, (int)heap_size + 5);
			fn(5, needle, s);
			fn(5, needle, ints);
			AS_CHECK(heap[s].type == VM_STRING && !strcmp(heap[s].s->text, "keep"), "AS7: a string argument changed");
			AS_CHECK(heap[ints].page && heap[ints].page->nr_vars == 1 && heap[ints].page->values[0].i == 7,
				 "AS7: an int array changed");
			AS_CHECK(live_slots() == before, "AS7: %ld slot(s) left by calls that do nothing",
				 (long)live_slots() - (long)before);
			heap_unref(s);
			heap_unref(ints);
			free_string(needle);
		}
		size_t before = live_slots();
		int got[32];
		for (int i = 0; i < 100; i++) {
			as_search(i % 3, 5, i % 2 ? "Area" : "", got, 32);
			as_search(i % 3, 7, "Area", got, 32);
		}
		AS_CHECK(live_slots() == before, "AS7: 200 searches left %ld slot(s)", (long)live_slots() - (long)before);
	}
	printf("  AS7 non-array arguments left alone; no slots left behind\n");

	/* AS8: Music@Exists */
	{
		int yes = as_music_exists("Area" AS_FS "Field");
		int also = as_music_exists("Area" AS_FS "Town");
		int no = as_music_exists("Area" AS_FS "Nothing");
		AS_CHECK(yes == 1, "AS8: Music@Exists of a title that is there gave %d", yes);
		AS_CHECK(also == 1, "AS8: Music@Exists of another title gave %d", also);
		AS_CHECK(no == 0, "AS8: Music@Exists of a missing title gave %d", no);
	}
	printf("  AS8 Music@Exists through the sound searcher\n");

	as_remove_data();
	printf("AFA-SEARCH %s %d failure(s)\n", as_failures ? "FAIL" : "PASS", as_failures);
	return as_failures ? 1 : 0;
}
