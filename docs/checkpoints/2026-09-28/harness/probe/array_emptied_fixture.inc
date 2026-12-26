/* array-emptied: an array that lost its last element is still an array of its
 * type, and a string literal leaves nothing behind.
 *
 * Original (static disassembly): Erase (0x647a60) removes through vtable
 * +0x5c (0x67f750), and the last element through 0x67f5a0 -> 0x67ec50; the
 * element type of the array (+0x10) is not written, whatever it is. X_A_INIT
 * with immediate 0 (a literal) leaves the elements unset (0x67fee0), and the
 * X_ASSIGN after it stores every one of them.
 *
 * In this VM Erase took the page away with the last element. The next Insert
 * or PushBack then made an array of ints, which releases none of the objects
 * it holds, and a list that moves an element to the front (Erase, then Insert
 * at 0) passes through this state whenever it holds one element. X_A_INIT made
 * an empty string for each element of a literal, which nothing released.
 *
 *   AE1  Erase of the only element, in arrays of strings, structs, wraps,
 *        interfaces (two slots) and options of interfaces (three), ints,
 *        floats and bools: no element is left, and the page has the type, the
 *        struct, the rank and the layout it had. PushBack and Insert into it
 *        take one reference, and it is given back when the array goes.
 *   AE2  The two other Erase overloads, by predicate and by another array.
 *   AE3  A list of the most recently used, AE_KEEP objects at most, used the
 *        way a cache uses it: Erase and Insert(0) on each use, PopBack of the
 *        oldest. An object that was dropped is destroyed at once, also the
 *        very first one, and every object is gone when the list is.
 *   AE4  A literal of strings: between X_A_INIT and X_ASSIGN the elements are
 *        none; afterwards they are the strings, one reference each; AE_CALLS
 *        times leaves no slot. Immediate 1 still gives empty strings.
 *   AE5  Version 13: Erase leaves no page, and X_A_INIT makes empty strings.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define AE_CALLS 50
#define AE_KEEP 3

static const struct {
	const char *name;
	enum ain_data_type type;
	int arg3, slots;
} ae_kinds[] = {
	{ "strings", AIN_ARRAY_STRING, 2, 1 }, { "structs", AIN_ARRAY_STRUCT, 2, 1 },
	{ "wraps", AIN_ARRAY, 0x10002, 1 }, { "interfaces", AIN_ARRAY, 0x10003, 2 },
	{ "options of interfaces", AIN_ARRAY, 0x30003, 3 }, { "ints", AIN_ARRAY_INT, 1, 1 },
	{ "floats", AIN_ARRAY_FLOAT, 1, 1 }, { "bools", AIN_ARRAY_BOOL, 1, 1 },
};
#define AE_NR_KINDS (sizeof ae_kinds / sizeof *ae_kinds)

static int ae_struct(void)
{
	int m, o = al_object("x", &m), no = heap[o].page->index;
	heap_unref(o);
	return no;
}

/* A new value for an array of kind k; a number for the plain ones. */
static int ae_value(int k, int sno)
{
	if (ae_kinds[k].arg3 == 1)
		return 7;
	return ae_kinds[k].type == AIN_ARRAY_STRING ? sf_str("green", -1) : alloc_struct(sno);
}

static int ae_array(int k, int sno)
{
	struct page *p = alloc_page(ARRAY_PAGE, ae_kinds[k].type, 0);
	p->array.rank = 1;
	p->array.struct_type = ae_kinds[k].type == AIN_ARRAY_STRUCT ? sno : ae_kinds[k].slots > 1 ? ae_kinds[k].slots : -1;
	p->array.elem_slots = ae_kinds[k].slots > 1 ? ae_kinds[k].slots : 0;
	return heap_alloc_page(p);
}

/* Stores a value: PushBack or Insert at 0. The value of operand 2 is handed
 * over, so it is given a reference for the call. */
static void ae_store(int k, int arr, int value, bool insert)
{
	int s[5], n = 0;
	s[n++] = arr;
	if (insert)
		s[n++] = 0;
	s[n++] = value;
	for (int i = 1; i < ae_kinds[k].slots; i++)
		s[n++] = 0;
	if (ae_kinds[k].arg3 == 2)
		heap_ref(value);
	hp_hll(insert ? "Insert" : "PushBack", 0, ae_kinds[k].arg3, n, s);
}

static void ae_check_empty(const char *what, int k, int arr, int sno)
{
	struct page *p = heap_index_valid(arr) ? heap[arr].page : NULL;
	XC_CHECK(p && p->type == ARRAY_PAGE && p->nr_vars == 0 && p->a_type == ae_kinds[k].type && p->array.rank == 1
		 && (ae_kinds[k].type != AIN_ARRAY_STRUCT || p->array.struct_type == sno)
		 && p->array.elem_slots == (ae_kinds[k].slots > 1 ? ae_kinds[k].slots : 0),
		 "an array of %s after %s: %s, type %d, %d slot(s), want type %d and none", ae_kinds[k].name, what,
		 p ? "a page" : "no page", p ? (int)p->a_type : -1, p ? p->nr_vars : -1, (int)ae_kinds[k].type);
}

static void ae1_erase(void)
{
	int sno = ae_struct();
	xc_ready();
	for (int k = 0; k < (int)AE_NR_KINDS; k++) {
		for (int insert = 0; insert < 2; insert++) {
			size_t before = live_slots();
			int arr = ae_array(k, sno), v = ae_value(k, sno);
			bool object = ae_kinds[k].arg3 != 1, copy = ae_kinds[k].type == AIN_ARRAY_STRUCT;
			ae_store(k, arr, v, insert);
			hp_hll("Erase", 0, ae_kinds[k].arg3, 3, (int[]){ arr, 0, 1 });
			ae_check_empty("Erase", k, arr, sno);
			XC_CHECK(!object || HEAP_REF(v) == 1, "Erase of one of %s: %d reference(s) left, want 1", ae_kinds[k].name,
				 object ? HEAP_REF(v) : 0);
			ae_store(k, arr, v, insert);
			struct page *p = heap[arr].page;
			XC_CHECK(p && p->a_type == ae_kinds[k].type && p->nr_vars == ae_kinds[k].slots && (copy || p->values[0].i == v)
				 && (!object || HEAP_REF(v) == (copy ? 1 : 2)),
				 "%s into an emptied array of %s: type %d, %d slot(s), %d reference(s)", insert ? "Insert" : "PushBack",
				 ae_kinds[k].name, p ? (int)p->a_type : -1, p ? p->nr_vars : -1, object ? HEAP_REF(v) : 0);
			heap_unref(arr);
			if (object) {
				XC_CHECK(HEAP_REF(v) == 1, "the emptied array of %s went: %d reference(s) left, want 1", ae_kinds[k].name,
					 HEAP_REF(v));
				heap_unref(v);
			}
			XC_CHECK(live_slots() == before, "%s, %s: %ld slot(s) are left", ae_kinds[k].name, insert ? "Insert" : "PushBack",
				 (long)live_slots() - (long)before);
		}
	}
}

/* (T value): true */
static int ae_yes(void)
{
	static const enum ain_data_type one[] = { AIN_REF_STRUCT };
	int f = al_function(AIN_BOOL, 1, 1, one);
	al_emit(PUSH, 1, 1);
	al_emit(RETURN, 0);
	return f;
}

static void ae2_overloads(void)
{
	int sno = ae_struct(), yes = ae_yes();
	al_commit();
	xc_ready();
	enum { WRAPS = 2 };
	for (int by_array = 0; by_array < 2; by_array++) {
		size_t before = live_slots();
		int arr = ae_array(WRAPS, sno), v = ae_value(WRAPS, sno);
		ae_store(WRAPS, arr, v, false);
		int other = ae_array(WRAPS, sno), out = 0;
		ae_store(WRAPS, other, v, false);
		int n = oa_hll("Erase", by_array ? 2 : 1, 0x10002, by_array ? 2 : 3,
			       by_array ? (int[]){ arr, other } : (int[]){ arr, -1, yes }, &out, 1);
		XC_CHECK(n == 1 && out == 1, "Erase %s: %d result(s), %d", by_array ? "of another array's elements" : "by predicate", n, out);
		heap_unref(other);
		ae_check_empty(by_array ? "Erase of another array's elements" : "Erase by predicate", WRAPS, arr, sno);
		ae_store(WRAPS, arr, v, true);
		heap_unref(arr);
		XC_CHECK(HEAP_REF(v) == 1, "the object has %d reference(s) left, want 1", HEAP_REF(v));
		heap_unref(v);
		XC_CHECK(live_slots() == before, "%ld slot(s) are left", (long)live_slots() - (long)before);
	}
}

static void ae3_recent(void)
{
	int sno = ae_struct();
	xc_ready();
	enum { WRAPS = 2, N = 8 };
	size_t before = live_slots();
	int list = ae_array(WRAPS, sno), o[N];
	uint32_t seq[N];
	for (int i = 0; i < N; i++) {
		o[i] = alloc_struct(sno);
		seq[i] = heap[o[i]].seq;
		hp_hll("Insert", 0, 0x10002, 3, (int[]){ list, 0, o[i] });
		heap_unref(o[i]);	/* the list alone has it now */
		for (int use = 0; use < 2; use++) {
			heap_ref(o[i]);
			hp_hll("Erase", 0, 0x10002, 3, (int[]){ list, 0, 1 });
			hp_hll("Insert", 0, 0x10002, 3, (int[]){ list, 0, o[i] });
			heap_unref(o[i]);
		}
		XC_CHECK(hp_alive(o[i], seq[i]) && HEAP_REF(o[i]) == 1, "object %d has %d reference(s) in the list, want 1", i,
			 hp_refs(o[i], seq[i]));
		if (hp_numof(list) > AE_KEEP)
			hp_hll("PopBack", 0, 0x10002, 1, (int[]){ list });
		for (int j = 0; j <= i; j++)
			XC_CHECK(hp_alive(o[j], seq[j]) == (j > i - AE_KEEP), "after object %d object %d is %s", i, j,
				 hp_alive(o[j], seq[j]) ? "still there" : "gone");
	}
	heap_unref(list);
	XC_CHECK(live_slots() == before, "%ld slot(s) are left after the list went", (long)live_slots() - (long)before);
}

static int ae_seen[4], ae_nseen, ae_seen_n = -1;

/* Library function stand-in: called between X_A_INIT and X_ASSIGN by the
 * program below through a script function whose first instruction is watched. */
static int ae_peek_fno = -1, ae_peek_arr;
static void array_emptied_probe_step(void)
{
	if (ae_peek_fno < 0 || !call_stack_ptr || call_stack[call_stack_ptr - 1].fno != ae_peek_fno
	    || instr_ptr != ain->functions[ae_peek_fno].address)
		return;
	int arr = heap[global_page_slot].page->values[ae_peek_arr].i;
	struct page *p = heap_index_valid(arr) ? heap[arr].page : NULL;
	ae_seen_n = p ? p->nr_vars : -1;
	ae_nseen = 0;
	for (int i = 0; p && i < p->nr_vars && i < 4; i++)
		ae_seen[ae_nseen++] = p->values[i].i;
}

static int ae_g_arr, ae_literal, ae_sized, ae_words[3];

/* var = [a, b, f()] and var = array of three, in a global array<string>. */
static void ae_programs(void)
{
	static struct ain_type string_elem = { .data = AIN_STRING, .struc = -1 };
	ae_g_arr = al_global(AIN_ARRAY, -1);
	ain->globals[ae_g_arr].type.array_type = &string_elem;
	ain->globals[ae_g_arr].type.rank = 1;
	for (int i = 0; i < 3; i++)
		ae_words[i] = al_string(al_elements[i]);
	ae_peek_fno = al_function(AIN_STRING, 0, 0, NULL);
	ae_peek_arr = ae_g_arr;
	al_emit(S_PUSH, 1, ae_words[2]);
	al_emit(RETURN, 0);
	int *prog[2] = { &ae_literal, &ae_sized };
	for (int sized = 0; sized < 2; sized++) {
		*prog[sized] = al_function(AIN_VOID, 0, 0, NULL);
		sra_emit_target(ae_g_arr);
		al_emit(PUSH, 1, 3);
		al_emit(X_A_INIT, 1, sized);
		if (!sized) {
			al_emit(X_DUP, 1, 1);
			al_emit(PUSH, 1, 0);
			al_emit(S_PUSH, 1, ae_words[0]);
			al_emit(S_PUSH, 1, ae_words[1]);
			al_emit(CALLFUNC, 1, ae_peek_fno);
			al_emit(X_ASSIGN, 1, 3);
			for (int i = 0; i < 3; i++)
				al_emit(POP, 0);
		}
		al_emit(POP, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
}

static void ae4_literal(void)
{
	ae_programs();
	xc_ready();
	al_run(ae_literal, 1);
	XC_CHECK(ae_seen_n == 3 && ae_seen[0] == -1 && ae_seen[1] == -1 && ae_seen[2] == -1,
		 "before the literal is stored: %d element(s), %d %d %d, want three times -1", ae_seen_n, ae_seen[0], ae_seen[1], ae_seen[2]);
	long left = al_run(ae_literal, AE_CALLS);
	XC_CHECK(left == 0, "%d literals of three strings left %ld slot(s)", AE_CALLS, left);
	int arr = al_global_value(ae_g_arr);
	XC_CHECK(hp_numof(arr) == 3 && heap[arr].page->a_type == AIN_ARRAY_STRING, "the literal has %d element(s)", hp_numof(arr));
	for (int i = 0; i < 3; i++)
		XC_CHECK(al_is(hp_elem(arr, i), al_elements[i], 1), "element %d is \"%s\" with %d reference(s)", i,
			 sra_text(hp_elem(arr, i)), HEAP_REF(hp_elem(arr, i)));
	al_run(ae_sized, 1);
	left = al_run(ae_sized, AE_CALLS);
	arr = al_global_value(ae_g_arr);
	XC_CHECK(left == 0 && hp_numof(arr) == 3, "%d arrays of three strings left %ld slot(s)", AE_CALLS, left);
	for (int i = 0; i < 3; i++)
		XC_CHECK(al_is(hp_elem(arr, i), "", 1), "element %d of a sized array is \"%s\", want an empty string", i,
			 sra_text(hp_elem(arr, i)));
	heap[global_page_slot].page->values[ae_g_arr].i = -1;
	heap_unref(arr);
}

static void ae5_legacy(void)
{
	int sno = ae_struct();
	xc_ready();
	int ints = ae_array(5, sno);
	ae_store(5, ints, 7, false);
	int fno = al_function(AIN_VOID, 0, 1, (const enum ain_data_type[]){ AIN_ARRAY_STRING });
	uint32_t at = ain->code_size;
	al_emit(X_A_INIT, 1, 0);
	al_commit();
	ain->version = 13;
	hp_hll("Erase", 0, 1, 3, (int[]){ ints, 0, 1 });
	int page = al_local(fno);
	int arr = al_init(page, 0, 2, at);
	ain->version = 14;
	XC_CHECK(heap[ints].page == NULL, "version 13: Erase of the only element left a page");
	XC_CHECK(hp_numof(arr) == 2 && al_is(hp_elem(arr, 0), "", 1) && al_is(hp_elem(arr, 1), "", 1),
		 "version 13: X_A_INIT 0 of two strings made %d element(s), \"%s\"", hp_numof(arr), sra_text(hp_elem(arr, 0)));
	heap_unref(page);
	heap_unref(ints);
}

static int test_array_emptied(void)
{
	static const struct xc_case cases[] = {
		{ "AE1", ae1_erase }, { "AE2", ae2_overloads }, { "AE3", ae3_recent }, { "AE4", ae4_literal }, { "AE5", ae5_legacy },
	};
	return xc_run("ARRAY-EMPTIED", cases, sizeof cases / sizeof *cases, 60);
}
