/* array-string-store: a string that a script hands to Array.PushBack, Add,
 * Insert, Fill or Realloc is the array's alone afterwards, and a value for
 * LowerBound, UpperBound or BinarySearch is given back.
 *
 * As with a lookup (array-string-lookup), the value of an hll_param with
 * type operand 2 comes with a reference of its own, and the original
 * releases every such value after the call (0x6734b0 at 0x66d782, 0x659d46).
 * In this VM PushBack, Add and Insert put the string's own slot in the array
 * with a reference of the array's; Fill and Realloc give every element a slot
 * of its own. Either way one reference is left in each element when the call
 * is over, and it has no temporary flag: function_call takes over the
 * reference of a flagged argument, which would be the array's when the
 * element is lent to a function (AT8).
 *
 * The programs are written with the opcodes of string-result-args and run by
 * the VM. The value is made in each of the ways of st_values: read from a
 * variable and from a member, a constant, an expression, and the results of
 * formats, library functions, functions and methods. The expected results
 * are written down from what the functions are for, not computed.
 *   AT1  PushBack
 *   AT2  Add
 *   AT3  Insert at 0
 *        ST_CALLS elements each: the text, one reference each, no flag, no
 *        two the same slot; no slot is left when the array is gone; the
 *        variable, the member and the constants are as they were.
 *   AT4  Fill(value) of four elements
 *   AT5  Fill(1, 2, value) of four elements
 *   AT6  Realloc(6, value) of four elements, then again with nothing to add
 *        the same; the elements that were not set are as they were.
 *   AT7  LowerBound, UpperBound and BinarySearch of a value in { "blue",
 *        "green", "red" }: the result, and no slot left over.
 *   AT8  A stored element lent to a function (without A_REF), to a method,
 *        copied into a call and joined, ST_CALLS times each: it is still
 *        there with its one reference.
 *   AT9  Taking the elements out again: PopBack, Erase, Free; ShallowCopy and
 *        Concat share them for as long as the other array lives.
 *   AT10 The option 0x20002: a string and none.
 *   AT11 Versions 13 and 11 give nothing back, as before.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define ST_CALLS 50

enum { ST_VARIABLE, ST_MEMBER, ST_CONSTANT, ST_EXPRESSION, ST_RESULTS, ST_NR_VALUES = ST_RESULTS + SRA_NR_VALUES };

static const struct {
	const char *name, *text;
	int lower, upper, search;	/* in { "blue", "green", "red" } */
} st_values[ST_NR_VALUES] = {
	{ "a variable", "green", 1, 2, 1 }, { "a member", "member", 2, 2, -1 }, { "a constant", "zz", 3, 3, -1 },
	{ "an expression", "zzy", 3, 3, -1 }, { "a format", "green-7", 2, 2, -1 }, { "ToUpper", "GREEN", 0, 0, -1 },
	{ "Int.ToString", "42", 0, 0, -1 }, { "Replace without a match", "green", 1, 2, 1 },
	{ "a returned format", "green-7", 2, 2, -1 }, { "ToUpper from a method", "GREEN", 0, 0, -1 },
	{ "ToUpper through two calls", "GREEN", 0, 0, -1 },
};

static void st_emit_value(int v)
{
	switch (v) {
	case ST_VARIABLE:
		sra_emit_copy(sra_g_word);
		break;
	case ST_MEMBER:
		al_emit_global(sra_g_obj);
		al_emit(PUSH, 1, sra_member);
		al_emit(X_REF, 1, 1);
		al_emit(A_REF, 0);
		break;
	case ST_CONSTANT:
		al_emit(S_PUSH, 1, sra_s_zz);
		break;
	case ST_EXPRESSION:
		al_emit(S_PUSH, 1, sra_s_zz);
		al_emit(S_PUSH, 1, sra_s_y);
		al_emit(S_ADD, 0);
		break;
	default:
		sra_emit_value(v - ST_RESULTS);
		break;
	}
}

/* A function that calls Array.name#ordinal on the array variable with the
 * given numbers and one of the values. */
static int st_program(const char *name, int ordinal, const int *ints, int v)
{
	int lib = bu_lib("Array"), f = oa_fn(name, ordinal), n = 0;
	const struct ain_hll_function *d = &ain->libraries[lib].functions[f];
	int fno = al_function(AIN_VOID, 0, 0, NULL);
	bool search = d->return_type.data == AIN_INT;
	if (search) {
		al_emit(PUSHGLOBALPAGE, 0);
		al_emit(PUSH, 1, sra_g_int);
	}
	al_emit_global(sra_g_arr);
	for (int a = 1; a < d->nr_arguments; a++) {
		if (d->arguments[a].type.data == AIN_HLL_PARAM && a == d->nr_arguments - 1)
			st_emit_value(v);
		else if (d->arguments[a].type.data == AIN_INT)
			al_emit(PUSH, 1, ints[n++]);
		else
			xc_env_fail("not the value overload");
	}
	al_emit(CALLHLL, 3, lib, f, 2);
	if (search) {
		al_emit(ASSIGN, 0);
		al_emit(POP, 0);
	} else if (d->return_type.data != AIN_VOID) {
		xc_env_fail("another result");
	}
	al_emit(RETURN, 0);
	return fno;
}

/* An array of the given words (alloc_array makes empty strings first). */
static int st_words(const char *const *words, int count)
{
	union vm_value n = { .i = count };
	int arr = heap_alloc_page(alloc_array(1, &n, AIN_ARRAY_STRING, -1, false));
	for (int i = 0; i < count; i++) {
		heap_unref(heap[arr].page->values[i].i);
		heap[arr].page->values[i].i = sf_str(words[i], -1);
	}
	return arr;
}

static int st_set_array(int arr)
{
	heap[global_page_slot].page->values[sra_g_arr].i = arr;
	return arr;
}

/* The values the strings are made of are as they were. */
static void st_check_sources(const char *what, int v)
{
	XC_CHECK(al_is(sra_word, "green", 1), "%s of %s: the variable has %d reference(s) and \"%s\"", what, st_values[v].name,
		 HEAP_REF(sra_word), sra_text(sra_word));
	struct string *text = heap[sra_word].s;
	XC_CHECK(text->ref == sra_owners(text), "%s of %s: the variable's string object is counted %d time(s), %d string(s) have it", what,
		 st_values[v].name, (int)text->ref, sra_owners(text));
	int m = heap[sra_object].page->values[sra_member].i;
	XC_CHECK(HEAP_REF(sra_object) == 1 && al_is(m, "member", 1), "%s of %s: the member changed (\"%s\")", what, st_values[v].name,
		 sra_text(m));
	XC_CHECK(!strcmp(ain->strings[sra_s_zz]->text, "zz") && !strcmp(ain->strings[sra_s_y]->text, "y"),
		 "%s of %s: a constant changed", what, st_values[v].name);
}

/* Element i: the text, and a count word of exactly 1 (no temporary flag). */
static bool st_element(int arr, int i, const char *text)
{
	int s = hp_elem(arr, i);
	return string_index_valid(s) && heap[s].ref == 1 && !strcmp(sra_text(s), text);
}

/* The elements [first, first + count) of total are the value, each with one
 * reference in a slot of its own; the others are the words of al_elements. */
static void st_check_array(const char *what, int v, int arr, int first, int count, int total)
{
	int bad = 0, same = 0, others = 0;
	XC_CHECK(hp_numof(arr) == total, "%s of %s: %d element(s), want %d", what, st_values[v].name, hp_numof(arr), total);
	for (int i = 0; i < hp_numof(arr); i++) {
		if (i >= first && i < first + count)
			bad += !st_element(arr, i, st_values[v].text);
		else
			others += i >= 4 || !st_element(arr, i, al_elements[i]);
		for (int j = 0; j < i; j++)
			same += hp_elem(arr, i) == hp_elem(arr, j);
	}
	int s = hp_elem(arr, first);
	XC_CHECK(!bad, "%s of %s: %d of %d element(s) wrong; the first is \"%s\" with the count word %#x, want \"%s\" with 0x1", what,
		 st_values[v].name, bad, count, sra_text(s), heap_index_valid(s) ? (unsigned)heap[s].ref : 0u, st_values[v].text);
	XC_CHECK(!others && !same, "%s of %s: %d other element(s) changed, %d pair(s) share a slot", what, st_values[v].name, others, same);
}

static void st_store(const char *name, int ordinal, const int *ints, bool words, int calls_, int first, int count, int total)
{
	int prog[ST_NR_VALUES];
	sra_setup();
	heap_unref(al_global_value(sra_g_arr));
	st_set_array(-1);
	for (int v = 0; v < ST_NR_VALUES; v++)
		prog[v] = st_program(name, ordinal, ints, v);
	al_commit();
	xc_ready();
	for (int v = 0; v < ST_NR_VALUES; v++) {
		size_t before = live_slots();
		int arr = st_set_array(words ? st_words(al_elements, 4) : hp_array(AIN_ARRAY_STRING, -1));
		al_run(prog[v], calls_);
		st_check_array(name, v, arr, first, count, total);
		long over = (long)live_slots() - (long)before - 1 - hp_numof(arr);
		XC_CHECK(over == 0, "%s of %s: %d call(s) left %ld slot(s) besides the array", name, st_values[v].name, calls_, over);
		heap_unref(arr);
		st_set_array(-1);
		XC_CHECK(live_slots() == before, "%s of %s: %ld slot(s) are left after the array went", name, st_values[v].name,
			 (long)live_slots() - (long)before);
		st_check_sources(name, v);
	}
}

static void at1_pushback(void) { st_store("PushBack", 0, NULL, false, ST_CALLS, 0, ST_CALLS, ST_CALLS); }
static void at2_add(void) { st_store("Add", 0, NULL, false, ST_CALLS, 0, ST_CALLS, ST_CALLS); }
static void at3_insert(void) { st_store("Insert", 0, (int[]){ 0 }, false, ST_CALLS, 0, ST_CALLS, ST_CALLS); }
static void at4_fill(void) { st_store("Fill", 0, NULL, true, ST_CALLS, 0, 4, 4); }
static void at5_fill_range(void) { st_store("Fill", 1, (int[]){ 1, 2 }, true, ST_CALLS, 1, 2, 4); }
static void at6_realloc(void) { st_store("Realloc", 1, (int[]){ 6 }, true, ST_CALLS, 4, 2, 6); }

static void at7_search(void)
{
	static const char *const names[] = { "LowerBound", "UpperBound", "BinarySearch" };
	static const char *const sorted[] = { "blue", "green", "red" };
	int prog[3][ST_NR_VALUES];
	sra_setup();
	heap_unref(al_global_value(sra_g_arr));
	int arr = st_set_array(st_words(sorted, 3));
	for (int f = 0; f < 3; f++)
		for (int v = 0; v < ST_NR_VALUES; v++)
			prog[f][v] = st_program(names[f], 0, NULL, v);
	al_commit();
	xc_ready();
	for (int f = 0; f < 3; f++) {
		for (int v = 0; v < ST_NR_VALUES; v++) {
			heap[global_page_slot].page->values[sra_g_int].i = -999;
			long left = al_run(prog[f][v], ST_CALLS);
			int want = f == 0 ? st_values[v].lower : f == 1 ? st_values[v].upper : st_values[v].search;
			XC_CHECK(al_global_value(sra_g_int) == want, "%s of %s: %d, want %d", names[f], st_values[v].name,
				 al_global_value(sra_g_int), want);
			XC_CHECK(left == 0, "%s of %s: %d call(s) left %ld slot(s)", names[f], st_values[v].name, ST_CALLS, left);
			for (int i = 0; i < 3; i++)
				XC_CHECK(st_element(arr, i, sorted[i]), "%s of %s: element %d changed", names[f], st_values[v].name, i);
			st_check_sources(names[f], v);
		}
	}
}

static void at8_lent(void)
{
	static const char *const how[] = { "lent to a function", "lent to a method", "copied into a call", "joined" };
	int store[ST_NR_VALUES], use[4];
	sra_setup();
	heap_unref(al_global_value(sra_g_arr));
	st_set_array(-1);
	for (int v = 0; v < ST_NR_VALUES; v++)
		store[v] = st_program("PushBack", 0, NULL, v);
	for (int u = 0; u < 4; u++) {
		use[u] = al_function(AIN_VOID, 0, 0, NULL);
		if (u == 1) {
			al_emit_global(sra_g_obj);
			al_emit(PUSH, 1, sra_sink1);
		}
		al_emit_global(sra_g_arr);
		al_emit(PUSH, 1, 1);
		al_emit(X_REF, 1, 1);
		if (u >= 2)
			al_emit(A_REF, 0);
		if (u == 3) {
			al_emit(S_PUSH, 1, sra_s_bar);
			al_emit(S_ADD, 0);
		}
		if (u == 1)
			al_emit(CALLMETHOD, 1, 1);
		else
			al_emit(CALLFUNC, 1, sra_sink1);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < ST_NR_VALUES; v++) {
		size_t before = live_slots();
		int arr = st_set_array(hp_array(AIN_ARRAY_STRING, -1));
		al_run(store[v], 3);
		int s = hp_elem(arr, 1);
		uint32_t seq = heap_get_seq(s);
		for (int u = 0; u < 4; u++) {
			char want[64];
			snprintf(want, sizeof want, u == 3 ? "%s|" : "%s", st_values[v].text);
			long left = al_run(use[u], ST_CALLS);
			XC_CHECK(hp_elem(arr, 1) == s && hp_alive(s, seq) && st_element(arr, 1, st_values[v].text),
				 "an element made of %s, %s %d times: %d reference(s), \"%s\"", st_values[v].name, how[u], ST_CALLS, hp_refs(s, seq),
				 sra_text(s));
			XC_CHECK(left == 0 && !strcmp(sra_text(al_global_value(sra_g_out)), want),
				 "an element made of %s, %s: \"%s\" arrived, want \"%s\"; %ld slot(s) left", st_values[v].name, how[u],
				 sra_text(al_global_value(sra_g_out)), want, left);
		}
		heap_unref(arr);
		st_set_array(-1);
		XC_CHECK(!hp_alive(s, seq) && live_slots() == before, "%s: %ld slot(s) are left after the array went", st_values[v].name,
			 (long)live_slots() - (long)before);
	}
}

static void at9_taken_out(void)
{
	int store[ST_NR_VALUES];
	sra_setup();
	heap_unref(al_global_value(sra_g_arr));
	st_set_array(-1);
	for (int v = 0; v < ST_NR_VALUES; v++)
		store[v] = st_program("PushBack", 0, NULL, v);
	al_commit();
	xc_ready();
	for (int v = 0; v < ST_NR_VALUES; v++) {
		const char *name = st_values[v].name, *text = st_values[v].text;
		size_t before = live_slots();
		int arr = st_set_array(hp_array(AIN_ARRAY_STRING, -1));
		al_run(store[v], 8);
		hp_hll("PopBack", 0, 2, 1, (int[]){ arr });
		XC_CHECK(live_slots() == before + 8, "PopBack of %s: %ld slot(s), want 8", name, (long)live_slots() - (long)before);
		hp_hll("Erase", 0, 2, 3, (int[]){ arr, 1, 2 });
		XC_CHECK(live_slots() == before + 6 && hp_numof(arr) == 5, "Erase of two of %s: %ld slot(s), want 6", name,
			 (long)live_slots() - (long)before);
		/* two arrays that share the elements, one after the other gone */
		int copy = oa_hll1("ShallowCopy", 0, 2, arr);
		int sum = hp_array(AIN_ARRAY_STRING, -1);
		hp_hll("Concat", 0, 2, 2, (int[]){ sum, arr });
		XC_CHECK(hp_numof(copy) == 5 && hp_numof(sum) == 5 && HEAP_REF(hp_elem(arr, 0)) == 3,
			 "%s in three arrays: %d, %d and %d element(s), %d reference(s), want 3", name, hp_numof(arr), hp_numof(copy),
			 hp_numof(sum), HEAP_REF(hp_elem(arr, 0)));
		heap_unref(arr);
		st_set_array(-1);
		heap_unref(copy);
		for (int i = 0; i < 5; i++)
			XC_CHECK(st_element(sum, i, text), "element %d of %s is \"%s\" after two of the three arrays went", i, name,
				 sra_text(hp_elem(sum, i)));
		XC_CHECK(live_slots() == before + 6, "%s: %ld slot(s) after two of the three arrays went, want 6", name,
			 (long)live_slots() - (long)before);
		hp_hll("Free", 0, 2, 1, (int[]){ sum });
		XC_CHECK(live_slots() == before + 1, "Free of %s: %ld slot(s), want 1", name, (long)live_slots() - (long)before);
		heap_unref(sum);
		XC_CHECK(live_slots() == before, "%s: %ld slot(s) are left at the end", name, (long)live_slots() - (long)before);
		st_check_sources("PushBack", v);
	}
}

static void at10_option(void)
{
	static const char *const names[] = { "PushBack", "Add" };
	xc_ready();
	for (int i = 0; i < 2; i++) {
		size_t before = live_slots();
		int arr = hp_array(AIN_ARRAY, -1), s = sf_str("green", -1);
		uint32_t seq = heap[s].seq;
		heap[s].ref |= HEAP_TEMP_FLAG;
		hp_hll(names[i], 0, 0x20002, 3, (int[]){ arr, s, 0 });
		XC_CHECK(hp_alive(s, seq) && heap[s].ref == 1 && hp_elem(arr, 0) == s && hp_elem(arr, 1) == 0,
			 "%s of an option of a string: element %d,%d with the count word %#x, want %d,0 with 0x1", names[i], hp_elem(arr, 0),
			 hp_elem(arr, 1), hp_alive(s, seq) ? (unsigned)heap[s].ref : 0u, s);
		size_t live = live_slots();
		hp_hll(names[i], 0, 0x20002, 3, (int[]){ arr, -1, 1 });
		XC_CHECK(live_slots() == live && hp_numof(arr) == 4 && hp_elem(arr, 2) == -1 && hp_elem(arr, 3) == 1,
			 "%s of none: element %d,%d, %ld slot(s) more or less", names[i], hp_elem(arr, 2), hp_elem(arr, 3),
			 (long)live_slots() - (long)live);
		heap_unref(arr);
		XC_CHECK(!hp_alive(s, seq) && live_slots() == before, "%s: %ld slot(s) are left after the option array went", names[i],
			 (long)live_slots() - (long)before);
	}
}

static void at11_legacy(void)
{
	static const int versions[] = { 13, 11 };
	static const struct { const char *name; int nslots, refs; } stores[] = { { "PushBack", 2, 2 }, { "Insert", 3, 2 } };
	xc_ready();
	for (int i = 0; i < 2; i++) {
		for (int k = 0; k < 2; k++) {
			int arr = hp_array(AIN_ARRAY_STRING, -1), s = sf_str("green", -1);
			uint32_t seq = heap[s].seq;
			heap[s].ref |= HEAP_TEMP_FLAG;
			ain->version = versions[i];
			hp_hll(stores[k].name, 0, 2, stores[k].nslots, k ? (int[]){ arr, 0, s } : (int[]){ arr, s });
			ain->version = 14;
			XC_CHECK(hp_alive(s, seq) && heap[s].ref == (stores[k].refs | HEAP_TEMP_FLAG),
				 "%s in version %d: the count word is %#x, want %#x", stores[k].name, versions[i],
				 hp_alive(s, seq) ? (unsigned)heap[s].ref : 0u, (unsigned)(stores[k].refs | HEAP_TEMP_FLAG));
			heap_unref(arr);
			while (hp_alive(s, seq))
				heap_unref(s);
		}
	}
}

static int test_array_string_store(void)
{
	static const struct xc_case cases[] = {
		{ "AT1", at1_pushback }, { "AT2", at2_add }, { "AT3", at3_insert }, { "AT4", at4_fill }, { "AT5", at5_fill_range },
		{ "AT6", at6_realloc }, { "AT7", at7_search }, { "AT8", at8_lent }, { "AT9", at9_taken_out }, { "AT10", at10_option },
		{ "AT11", at11_legacy },
	};
	return xc_run("ARRAY-STRING-STORE", cases, sizeof cases / sizeof *cases, 120);
}
