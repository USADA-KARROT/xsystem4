/* array-string-lookup: a string that a script hands to Array.IsExist, Find or
 * FindLast to look for is given back when the call returns.
 *
 * The bytecode makes the value of an hll_param with type operand 2 with an
 * instruction that leaves a reference of its own (A_REF, S_PUSH, a string
 * expression, a function's result; hll-param-handover HP8 checks every call
 * site of the AIN). The original releases every such value after the call
 * (0x6734b0 at 0x66d782, 0x659d46). These functions only compare the string,
 * so nothing else holds that reference afterwards.
 *
 * The scripts are small programs written here with the game's own opcodes and
 * run by the VM; the Array functions are called through the AIN declarations.
 * The array is { "red", "green", "blue", "green" }; the word looked for is
 * "green" or "violet", which is not there. The expected results are written
 * down from what the functions are for, not computed.
 *   AL1  IsExist(value)
 *   AL2  Find(value)
 *   AL3  Find(begin, end, value), end exclusive
 *   AL4  FindLast(value)
 *   AL5  FindLast(begin, end, value), end inclusive
 *        each with the word read from a variable, from a member of a struct,
 *        from a constant, from an expression and from a function's result,
 *        there and not there, AL_CALLS times: the result, no slot left over,
 *        and the variable, the member, the constant and the elements as they
 *        were, each with its one reference.
 *   AL6  What is not handed over is not released: the operand 0x10002 (a
 *        wrap: the caller keeps its reference), the operand 1 (a plain value
 *        that happens to be the number of a live string slot), the empty
 *        option (0x20002, -1), and version 13.
 *   AL7  Functions that store the string (PushBack, Insert, Add; see
 *        array-string-store): the element is there and readable after the
 *        call, and emptying the array releases nothing that the variable or
 *        the next array needs.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define AL_CALLS 200

/* ---- small programs ------------------------------------------------------ */

static uint8_t *al_code;
static size_t al_len, al_cap;
static int al_next_fno, al_next_string;

static void al_emit(enum opcode op, int nargs, ...)
{
	if (al_len + 2 + 4 * nargs > al_cap) {
		al_cap = al_cap ? al_cap * 2 : 1024;
		al_code = xrealloc(al_code, al_cap);
	}
	if (instructions[op].nr_args != nargs) {
		printf("  ENVIRONMENT: opcode %d takes %d arguments, not %d\n", op, instructions[op].nr_args, nargs);
		xc_env_fail("opcode");
	}
	LittleEndian_putW(al_code, al_len, op);
	al_len += 2;
	va_list ap;
	va_start(ap, nargs);
	for (int i = 0; i < nargs; i++) {
		LittleEndian_putDW(al_code, al_len, va_arg(ap, int));
		al_len += 4;
	}
	va_end(ap);
}

/* The next function of the AIN from its end, declared anew; its code is what
 * is emitted from here on. The first nargs of the nvars variables are its
 * arguments. (Every case runs in a process of its own.) */
static int al_function(enum ain_data_type ret, int nargs, int nvars, const enum ain_data_type *types)
{
	int fno = (al_next_fno ? al_next_fno : ain->nr_functions) - 1;
	if (fno < 1 || fno == ain->main || fno == ain->alloc)
		xc_env_fail("function");
	al_next_fno = fno;
	struct ain_variable *vars = xcalloc(nvars ? nvars : 1, sizeof *vars);
	for (int i = 0; i < nvars; i++) {
		vars[i].name = strdup("v");
		vars[i].type = (struct ain_type){ .data = types[i], .struc = -1 };
	}
	ain->functions[fno] = (struct ain_function){
		.address = ain->code_size + al_len, .name = strdup("probe"),
		.return_type = { .data = ret, .struc = -1 }, .nr_args = nargs, .nr_vars = nvars,
		.struct_type = -1, .enum_type = -1, .vars = vars,
	};
	func_flags[fno] = 0;
	return fno;
}

/* Puts what was emitted behind the AIN's code. */
static void al_commit(void)
{
	uint8_t *code = xmalloc(ain->code_size + al_len);
	memcpy(code, ain->code, ain->code_size);
	memcpy(code + ain->code_size, al_code, al_len);
	ain->code = code;
	ain->code_size += al_len;
	al_len = 0;
}

/* A constant of the string table. */
static int al_string(const char *text)
{
	if (al_next_string >= ain->nr_strings)
		xc_env_fail("string");
	ain->strings[al_next_string] = make_string(text, strlen(text));
	return al_next_string++;
}

/* A global variable of the given type, from the end of the table. */
static int al_global(enum ain_data_type type, int value)
{
	static int next;
	int g = (next ? next : ain->nr_globals) - 1;
	if (g < 0)
		xc_env_fail("global");
	next = g;
	ain->globals[g].type = (struct ain_type){ .data = type, .struc = -1 };
	heap[global_page_slot].page->values[g].i = value;
	return g;
}

static int al_global_value(int g) { return heap[global_page_slot].page->values[g].i; }

static void al_emit_global(int g)
{
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g);
	al_emit(X_REF, 1, 1);
}

/* Runs a function without arguments n times; the slots it left behind. */
static long al_run(int fno, int n)
{
	int sp = stack_ptr, csp = call_stack_ptr;
	size_t before = live_slots();
	for (int i = 0; i < n; i++)
		vm_call(fno, -1);
	if (stack_ptr != sp || call_stack_ptr != csp) {
		XC_CHECK(false, "a program left the stack at %d (was %d), %d frame(s) (were %d)", stack_ptr, sp, call_stack_ptr, csp);
		stack_ptr = sp;
	}
	return (long)live_slots() - (long)before;
}

static bool al_is(int slot, const char *text, int refs)
{
	return heap_index_valid(slot) && heap[slot].type == VM_STRING && heap[slot].s
		&& !strcmp(heap[slot].s->text, text) && HEAP_REF(slot) == refs;
}

/* A struct with a string member and no code of its own. */
static int al_object(const char *text, int *member)
{
	for (int i = 0; i < ain->nr_structures; i++) {
		struct ain_struct *s = &ain->structures[i];
		if (s->constructor > 0 || s->destructor > 0 || s->nr_interfaces > 0 || s->nr_vmethods > 0
		    || s->nr_members > 8 || struct_flags[i])
			continue;
		bool plain = s->nr_members > 0;
		*member = -1;
		for (int m = 0; m < s->nr_members; m++) {
			enum ain_data_type t = s->members[m].type.data;
			if (t == AIN_STRING && *member < 0)
				*member = m;
			plain &= t == AIN_STRING || t == AIN_INT || t == AIN_BOOL || t == AIN_FLOAT;
		}
		if (!plain || *member < 0)
			continue;
		int o = alloc_struct(i);
		int old = heap[o].page->values[*member].i;
		if (old > 0)
			heap_unref(old);
		heap[o].page->values[*member].i = sf_str(text, -1);
		return o;
	}
	xc_env_fail("no plain struct with a string member");
	return -1;
}

/* ---- the lookups --------------------------------------------------------- */

static const char *const al_elements[] = { "red", "green", "blue", "green" };

static int al_word_array(void)
{
	union vm_value n = { .i = 4 };
	int arr = heap_alloc_page(alloc_array(1, &n, AIN_ARRAY_STRING, -1, false));
	for (int i = 0; i < 4; i++)
		heap[arr].page->values[i].i = sf_str(al_elements[i], -1);
	return arr;
}

enum al_from { AL_VARIABLE, AL_MEMBER, AL_CONSTANT, AL_EXPRESSION, AL_RESULT, AL_NR_FROM };
static const char *const al_from_name[] = { "a variable", "a member", "a constant", "an expression", "a function's result" };

static void al_lookup(const char *name, int ordinal, int begin, int end, int there, int not_there)
{
	int lib = bu_lib("Array"), f = oa_fn(name, ordinal);
	bool range = ain->libraries[lib].functions[f].nr_arguments == 4;
	if (range != (begin >= 0) || ain->libraries[lib].functions[f].arguments[range ? 3 : 1].type.data != AIN_HLL_PARAM)
		xc_env_fail("not the value overload");
	int arr = al_word_array(), g_arr = al_global(AIN_ARRAY, arr), g_out = al_global(AIN_INT, 0);
	int prog[AL_NR_FROM][2], word[2], object[2], constant[2], member = 0;
	static const char *const text[2] = { "violet", "green" };
	static const char *const half[2][2] = { { "vio", "let" }, { "gre", "en" } };
	for (int is = 0; is < 2; is++) {
		int g_word = al_global(AIN_STRING, word[is] = sf_str(text[is], -1));
		int g_obj = al_global(AIN_STRUCT, object[is] = al_object(text[is], &member));
		constant[is] = al_string(text[is]);
		int h0 = al_string(half[is][0]), h1 = al_string(half[is][1]);
		int getter = al_function(AIN_STRING, 0, 0, NULL);
		al_emit_global(g_word);
		al_emit(A_REF, 0);
		al_emit(RETURN, 0);
		for (int from = 0; from < AL_NR_FROM; from++) {
			prog[from][is] = al_function(AIN_VOID, 0, 0, NULL);
			al_emit(PUSHGLOBALPAGE, 0);
			al_emit(PUSH, 1, g_out);
			al_emit_global(g_arr);
			if (range) {
				al_emit(PUSH, 1, begin);
				al_emit(PUSH, 1, end);
			}
			switch (from) {
			case AL_VARIABLE:
				al_emit_global(g_word);
				al_emit(A_REF, 0);
				break;
			case AL_MEMBER:
				al_emit_global(g_obj);
				al_emit(PUSH, 1, member);
				al_emit(X_REF, 1, 1);
				al_emit(A_REF, 0);
				break;
			case AL_CONSTANT:
				al_emit(S_PUSH, 1, constant[is]);
				break;
			case AL_EXPRESSION:
				al_emit(S_PUSH, 1, h0);
				al_emit(S_PUSH, 1, h1);
				al_emit(S_ADD, 0);
				break;
			default:
				al_emit(CALLFUNC, 1, getter);
				break;
			}
			al_emit(CALLHLL, 3, lib, f, 2);
			al_emit(ASSIGN, 0);
			al_emit(POP, 0);
			al_emit(RETURN, 0);
		}
	}
	al_commit();
	xc_ready();
	for (int from = 0; from < AL_NR_FROM; from++) {
		for (int is = 0; is < 2; is++) {
			heap[global_page_slot].page->values[g_out].i = -999;
			long left = al_run(prog[from][is], AL_CALLS);
			int got = al_global_value(g_out), want = is ? there : not_there;
			XC_CHECK(got == want, "%s of \"%s\" from %s: %d, want %d", name, text[is], al_from_name[from], got, want);
			XC_CHECK(left == 0, "%s of \"%s\" from %s: %d calls left %ld slot(s)", name, text[is], al_from_name[from], AL_CALLS, left);
			XC_CHECK(al_is(word[is], text[is], 1), "after %s from %s the variable changed (%d reference(s))", name,
				 al_from_name[from], HEAP_REF(word[is]));
			int m = heap[object[is]].page->values[member].i;
			XC_CHECK(al_is(m, text[is], 1), "after %s from %s the member changed", name, al_from_name[from]);
			XC_CHECK(!strcmp(ain->strings[constant[is]]->text, text[is]), "after %s from %s the constant changed", name,
				 al_from_name[from]);
			for (int i = 0; i < 4; i++)
				XC_CHECK(heap[arr].page->nr_vars == 4 && al_is(heap[arr].page->values[i].i, al_elements[i], 1),
					 "after %s from %s element %d changed", name, al_from_name[from], i);
		}
	}
}

static void al1_isexist(void) { al_lookup("IsExist", 0, -1, -1, 1, 0); }
static void al2_find(void) { al_lookup("Find", 0, -1, -1, 1, -1); }
static void al3_find_range(void) { al_lookup("Find", 1, 2, 4, 3, -1); }
static void al4_findlast(void) { al_lookup("FindLast", 0, -1, -1, 3, -1); }
static void al5_findlast_range(void) { al_lookup("FindLast", 1, 0, 2, 1, -1); }

/* The result of a lookup called with these slots and type operand. */
static int al_call(const char *name, int ordinal, int arg3, int nslots, const int *slots)
{
	int out = -999, n = oa_hll(name, ordinal, arg3, nslots, slots, &out, 1);
	XC_CHECK(n == 1, "%s left %d result(s), want 1", name, n);
	return out;
}

static void al6_not_handed_over(void)
{
	static const struct { const char *fn; int ordinal; int found; } calls_[] = {
		{ "IsExist", 0, 1 }, { "Find", 0, 1 }, { "FindLast", 0, 3 },
	};
	int arr = al_word_array(), word = sf_str("green", -1);
	union vm_value n = { .i = 2 };
	int ints = heap_alloc_page(alloc_array(1, &n, AIN_ARRAY_INT, -1, false));
	heap[ints].page->values[0].i = 5;
	heap[ints].page->values[1].i = word;
	xc_ready();
	for (unsigned i = 0; i < sizeof calls_ / sizeof *calls_; i++) {
		size_t before = live_slots();
		int got = al_call(calls_[i].fn, calls_[i].ordinal, 0x10002, 2, (int[]){ arr, word });
		XC_CHECK(got == calls_[i].found && al_is(word, "green", 1), "%s of a borrowed string: %d with %d reference(s) left, want %d with 1",
			 calls_[i].fn, got, HEAP_REF(word), calls_[i].found);
		got = al_call(calls_[i].fn, calls_[i].ordinal, 1, 2, (int[]){ ints, word });
		XC_CHECK(got == 1 && al_is(word, "green", 1), "%s of a number equal to a string slot: %d with %d reference(s) left, want 1 with 1",
			 calls_[i].fn, got, HEAP_REF(word));
		ain->version = 13;
		got = al_call(calls_[i].fn, calls_[i].ordinal, 2, 2, (int[]){ arr, word });
		ain->version = 14;
		XC_CHECK(got == calls_[i].found && al_is(word, "green", 1), "%s in version 13: %d with %d reference(s) left, want %d with 1",
			 calls_[i].fn, got, HEAP_REF(word), calls_[i].found);
		XC_CHECK(live_slots() == before, "%s: %ld slot(s) more or less", calls_[i].fn, (long)live_slots() - (long)before);
	}
	size_t before = live_slots();
	int got = al_call("IsExist", 0, 0x20002, 3, (int[]){ arr, -1, 1 });
	XC_CHECK(got == 0 && live_slots() == before && al_is(word, "green", 1), "IsExist of an empty option: %d, %ld slot(s) more or less", got,
		 (long)live_slots() - (long)before);
}

static void al7_stored(void)
{
	int lib = bu_lib("Array"), word = sf_str("green", -1);
	int g_word = al_global(AIN_STRING, word), g_arr = al_global(AIN_ARRAY, -1);
	static const char *const names[] = { "PushBack", "Insert", "Add" };
	int prog[3];
	for (int i = 0; i < 3; i++) {
		int f = oa_fn(names[i], 0);
		struct ain_hll_function *d = &ain->libraries[lib].functions[f];
		prog[i] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit_global(g_arr);
		for (int a = 1; a < d->nr_arguments; a++) {
			if (d->arguments[a].type.data == AIN_HLL_PARAM) {
				al_emit_global(g_word);
				al_emit(A_REF, 0);
			} else if (d->arguments[a].type.data == AIN_INT) {
				al_emit(PUSH, 1, 0);
			} else {
				xc_env_fail("a storing function with another argument");
			}
		}
		al_emit(CALLHLL, 3, lib, f, 2);
		if (d->return_type.data != AIN_VOID)
			al_emit(POP, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int i = 0; i < 3; i++) {
		for (int round = 0; round < 2; round++) {
			int arr = hp_array(AIN_ARRAY_STRING, -1);
			heap[global_page_slot].page->values[g_arr].i = arr;
			al_run(prog[i], AL_CALLS);
			struct page *p = heap[arr].page;
			XC_CHECK(p && p->nr_vars == AL_CALLS, "%s: %d element(s) after %d calls", names[i], p ? p->nr_vars : 0, AL_CALLS);
			int bad = 0;
			for (int k = 0; p && k < p->nr_vars; k++) {
				int s = p->values[k].i;
				bad += !(string_index_valid(s) && heap[s].s && !strcmp(heap[s].s->text, "green"));
				for (int j = 0; j < k; j++)
					bad += p->values[j].i == s;
			}
			XC_CHECK(!bad, "%s: %d stored element(s) are gone, changed or the same", names[i], bad);
			heap_unref(arr);
			heap[global_page_slot].page->values[g_arr].i = -1;
			XC_CHECK(al_is(word, "green", 1), "after the array of %s went the variable has %d reference(s), want 1", names[i], HEAP_REF(word));
		}
	}
}

static int test_array_string_lookup(void)
{
	static const struct xc_case cases[] = {
		{ "AL1", al1_isexist }, { "AL2", al2_find }, { "AL3", al3_find_range }, { "AL4", al4_findlast },
		{ "AL5", al5_findlast_range }, { "AL6", al6_not_handed_over }, { "AL7", al7_stored },
	};
	return xc_run("ARRAY-STRING-LOOKUP", cases, sizeof cases / sizeof *cases, 120);
}
