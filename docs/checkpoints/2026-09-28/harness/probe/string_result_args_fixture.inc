/* string-result-args: a string made by a format (S_MOD) or returned by a
 * library function belongs to the script; passing it straight to a function
 * hands that one reference over, and nothing is left when the function ends.
 *
 * function_call takes over the reference of a string argument that has the
 * temporary flag and adds one to any other (a borrowed variable). A result
 * without the flag would keep a reference nobody gives back. The flag must not
 * be on a string that is stored: its variable, if it is lent to a function
 * later, would lose its own reference (SR5, SR7, SR8).
 *
 * The programs are written here with the instruction sequences the game's
 * compiler makes (al_emit etc. of array-string-lookup) and run by the VM; the
 * library functions are called through the AIN declarations. Every case does
 * the same thing SRA_CALLS times with each of these strings:
 *   a format of a variable and a number, "green-7"
 *   String.ToUpper of the variable, "GREEN" (a string of its own)
 *   Int.ToString of a variable, "42"
 *   String.Replace of a word that is not there, "green" (the variable's own
 *     string object, shared by the library function)
 *   the format returned through two functions
 *   ToUpper returned by a method, and by a method and a function
 * and compares the text that arrived, the slots left over, and the variables.
 *   SR1  the only argument of a function
 *   SR2  the first argument, with a constant, a number, a copied variable and
 *        another format after it
 *   SR3  the only argument of a method
 *   SR4  the first argument of a method, with the same after it
 *   SR5  stored in a variable (X_ASSIGN), then the variable copied into a
 *        call and lent to one
 *   SR6  stored with S_ASSIGN in a new local variable and in a used one
 *   SR7  stored in a member of a struct, then the member lent to a call
 *   SR8  stored in an element of an array, then the element lent to a call
 *   SR9  an argument of a library function: a string (String.Contains) and
 *        an hll_param that is only compared (Array.IsExist)
 *   SR10 joined with another string and compared with one
 *   SR11 not used
 *   SR12 appended to an array with PushBack: every element is there with the
 *        right text, and nothing is left when the array is gone.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define SRA_CALLS 200

enum sra_value { SRA_FORMAT, SRA_UPPER, SRA_NUMBER, SRA_SHARED, SRA_FORMAT_RETURNED, SRA_UPPER_METHOD, SRA_UPPER_RETURNED, SRA_NR_VALUES };
static const struct { const char *name, *text; } sra_values[SRA_NR_VALUES] = {
	{ "a format", "green-7" }, { "ToUpper", "GREEN" }, { "Int.ToString", "42" }, { "Replace without a match", "green" },
	{ "a returned format", "green-7" }, { "ToUpper from a method", "GREEN" }, { "ToUpper through two calls", "GREEN" },
};

static int sra_word, sra_g_word, sra_g_num, sra_g_obj, sra_object, sra_member;
static int sra_g_out, sra_g_int, sra_g_var, sra_g_arr, sra_g_hay;
static int sra_s_format, sra_s_zz, sra_s_y, sra_s_bar;
static int sra_fmt2, sra_up_method, sra_up2;	/* functions that return a string */
static int sra_sink1, sra_sink5;			/* functions and methods that take one */

static void sra_hll(const char *libname, const char *name, int nargs)
{
	int lib = ain_get_library(ain, libname);
	if (lib < 0)
		xc_env_fail("library");
	for (int i = 0; i < ain->libraries[lib].nr_functions; i++) {
		struct ain_hll_function *f = &ain->libraries[lib].functions[i];
		if (!strcmp(f->name, name) && f->nr_arguments == nargs) {
			al_emit(CALLHLL, 3, lib, i, 0);
			return;
		}
	}
	xc_env_fail("library function");
}

static void sra_emit_copy(int g) { al_emit_global(g); al_emit(A_REF, 0); }

static void sra_emit_format(void)
{
	al_emit(S_PUSH, 1, sra_s_format);
	sra_emit_copy(sra_g_word);
	al_emit(S_MOD, 1, 4);
	al_emit(PUSH, 1, 7);
	al_emit(S_MOD, 1, 2);
}

static void sra_emit_upper(void) { al_emit_global(sra_g_word); sra_hll("String", "ToUpper", 1); }

static void sra_emit_value(int v)
{
	switch (v) {
	case SRA_FORMAT:
		sra_emit_format();
		break;
	case SRA_UPPER:
		sra_emit_upper();
		break;
	case SRA_NUMBER:
		al_emit(PUSHGLOBALPAGE, 0);
		al_emit(PUSH, 1, sra_g_num);
		al_emit(PUSH, 1, 0);
		sra_hll("Int", "ToString", 2);
		break;
	case SRA_SHARED:
		al_emit_global(sra_g_word);
		al_emit(S_PUSH, 1, sra_s_zz);
		al_emit(S_PUSH, 1, sra_s_y);
		sra_hll("String", "Replace", 3);
		break;
	case SRA_FORMAT_RETURNED:
		al_emit(CALLFUNC, 1, sra_fmt2);
		break;
	case SRA_UPPER_METHOD:
		al_emit_global(sra_g_obj);
		al_emit(PUSH, 1, sra_up_method);
		al_emit(CALLMETHOD, 1, 0);
		break;
	default:
		al_emit(CALLFUNC, 1, sra_up2);
		break;
	}
}

/* The start of an assignment to a string variable: the variable, and its old
 * string given back. */
static void sra_emit_target(int g)
{
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g);
	al_emit(X_DUP, 1, 2);
	al_emit(X_REF, 1, 1);
	al_emit(DELETE, 0);
}

static void sra_emit_store(void) { al_emit(X_ASSIGN, 1, 1); al_emit(POP, 0); }

static void sra_emit_argument(int n)
{
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, n);
	al_emit(X_REF, 1, 1);
	al_emit(A_REF, 0);
}

static void sra_setup(void)
{
	sra_word = sf_str("green", -1);
	sra_object = al_object("member", &sra_member);
	sra_g_word = al_global(AIN_STRING, sra_word);
	sra_g_num = al_global(AIN_INT, 42);
	sra_g_obj = al_global(AIN_STRUCT, sra_object);
	sra_g_out = al_global(AIN_STRING, sf_str("", -1));
	sra_g_var = al_global(AIN_STRING, sf_str("", -1));
	sra_g_int = al_global(AIN_INT, 0);
	sra_g_arr = al_global(AIN_ARRAY, al_word_array());
	sra_g_hay = al_global(AIN_STRING, sf_str("GREEN and green-7 are 42", -1));
	sra_s_format = al_string("%s-%d");
	sra_s_zz = al_string("zz");
	sra_s_y = al_string("y");
	sra_s_bar = al_string("|");

	int fmt = al_function(AIN_STRING, 0, 0, NULL);
	sra_emit_format();
	al_emit(RETURN, 0);
	sra_fmt2 = al_function(AIN_STRING, 0, 0, NULL);
	al_emit(CALLFUNC, 1, fmt);
	al_emit(RETURN, 0);
	sra_up_method = al_function(AIN_STRING, 0, 0, NULL);
	sra_emit_upper();
	al_emit(RETURN, 0);
	sra_up2 = al_function(AIN_STRING, 0, 0, NULL);
	al_emit_global(sra_g_obj);
	al_emit(PUSH, 1, sra_up_method);
	al_emit(CALLMETHOD, 1, 0);
	al_emit(RETURN, 0);

	/* (string a): out = a */
	static const enum ain_data_type one[] = { AIN_STRING };
	sra_sink1 = al_function(AIN_VOID, 1, 1, one);
	sra_emit_target(sra_g_out);
	sra_emit_argument(0);
	sra_emit_store();
	al_emit(RETURN, 0);

	/* (string a, int n, int m, string t, string u): out = a|t|u, int = n + m */
	static const enum ain_data_type five[] = { AIN_STRING, AIN_INT, AIN_INT, AIN_STRING, AIN_STRING };
	sra_sink5 = al_function(AIN_VOID, 5, 5, five);
	sra_emit_target(sra_g_out);
	sra_emit_argument(0);
	for (int i = 3; i < 5; i++) {
		al_emit(S_PUSH, 1, sra_s_bar);
		al_emit(S_ADD, 0);
		sra_emit_argument(i);
		al_emit(S_ADD, 0);
	}
	sra_emit_store();
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, sra_g_int);
	for (int i = 1; i < 3; i++) {
		al_emit(PUSHLOCALPAGE, 0);
		al_emit(PUSH, 1, i);
		al_emit(REF, 0);
	}
	al_emit(ADD, 0);
	al_emit(ASSIGN, 0);
	al_emit(POP, 0);
	al_emit(RETURN, 0);
}

static void sra_emit_more_arguments(void)
{
	al_emit(PUSH, 1, 5);
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, sra_g_num);
	al_emit(REF, 0);
	sra_emit_copy(sra_g_word);
	sra_emit_format();
}

static const char *sra_text(int slot)
{
	return string_index_valid(slot) && heap[slot].s ? heap[slot].s->text : "(no string)";
}

/* How many strings of the heap have this string object. */
static int sra_owners(const struct string *s)
{
	int n = 0;
	for (size_t i = 1; i < heap_size; i++)
		n += string_index_valid((int)i) && heap[i].s == s;
	return n;
}

/* Runs the program of one value; what arrived, what was left, and the values
 * the strings were made of. */
static void sra_check(int v, int prog, const char *what, const char *want)
{
	int out = al_global_value(sra_g_out);
	struct string *s = heap[out].s;
	heap[out].s = make_string("none", 4);
	free_string(s);
	long left = al_run(prog, SRA_CALLS);
	if (want)
		XC_CHECK(!strcmp(sra_text(al_global_value(sra_g_out)), want), "%s %s: \"%s\" arrived, want \"%s\"", sra_values[v].name, what,
			 sra_text(al_global_value(sra_g_out)), want);
	XC_CHECK(left == 0, "%s %s: %d time(s) left %ld slot(s)", sra_values[v].name, what, SRA_CALLS, left);
	XC_CHECK(al_is(sra_word, "green", 1), "%s %s: the variable it was made of changed (%d reference(s))", sra_values[v].name, what,
		 HEAP_REF(sra_word));
	struct string *text = heap[sra_word].s;
	XC_CHECK(text->ref == sra_owners(text), "%s %s: the variable's string object is counted %d time(s), %d string(s) have it",
		 sra_values[v].name, what, (int)text->ref, sra_owners(text));
	XC_CHECK(HEAP_REF(sra_object) == 1, "%s %s: the object has %d reference(s), want 1", sra_values[v].name, what, HEAP_REF(sra_object));
}

/* A stored string is an ordinary one: one reference, no temporary flag. */
static void sra_check_stored(int v, int slot, const char *where)
{
	XC_CHECK(string_index_valid(slot) && heap[slot].ref == 1 && !strcmp(sra_text(slot), sra_values[v].text),
		 "%s stored in %s: \"%s\" with the reference count %#x, want \"%s\" with 1", sra_values[v].name, where, sra_text(slot),
		 heap_index_valid(slot) ? heap[slot].ref : 0, sra_values[v].text);
}

static void sra_arguments(bool method, bool more)
{
	int prog[SRA_NR_VALUES];
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 0, NULL);
		if (method) {
			al_emit_global(sra_g_obj);
			al_emit(PUSH, 1, more ? sra_sink5 : sra_sink1);
		}
		sra_emit_value(v);
		if (more)
			sra_emit_more_arguments();
		if (method)
			al_emit(CALLMETHOD, 1, more ? 5 : 1);
		else
			al_emit(CALLFUNC, 1, more ? sra_sink5 : sra_sink1);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		char want[64];
		snprintf(want, sizeof want, more ? "%s|green|green-7" : "%s", sra_values[v].text);
		sra_check(v, prog[v], method ? "passed to a method" : "passed to a function", want);
		if (more)
			XC_CHECK(al_global_value(sra_g_int) == 47, "the numbers after %s: %d, want 47", sra_values[v].name, al_global_value(sra_g_int));
	}
}

static void sra1_function(void) { sra_arguments(false, false); }
static void sra2_function_more(void) { sra_arguments(false, true); }
static void sra3_method(void) { sra_arguments(true, false); }
static void sra4_method_more(void) { sra_arguments(true, true); }

static void sra5_variable(void)
{
	int prog[SRA_NR_VALUES];
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 0, NULL);
		sra_emit_target(sra_g_var);
		sra_emit_value(v);
		sra_emit_store();
		sra_emit_copy(sra_g_var);
		al_emit(CALLFUNC, 1, sra_sink1);
		for (int i = 0; i < 2; i++) {
			al_emit_global(sra_g_var);
			al_emit(CALLFUNC, 1, sra_sink1);
		}
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		sra_check(v, prog[v], "stored in a variable", sra_values[v].text);
		sra_check_stored(v, al_global_value(sra_g_var), "a variable");
	}
}

static void sra6_s_assign(void)
{
	int prog[SRA_NR_VALUES];
	static const enum ain_data_type one[] = { AIN_STRING };
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 1, one);
		for (int i = 0; i < 2; i++) {
			al_emit(PUSHLOCALPAGE, 0);
			al_emit(PUSH, 1, 0);
			sra_emit_value(v);
			al_emit(S_ASSIGN, 0);
			al_emit(DELETE, 0);
		}
		sra_emit_argument(0);
		al_emit(CALLFUNC, 1, sra_sink1);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++)
		sra_check(v, prog[v], "stored with S_ASSIGN", sra_values[v].text);
}

/* The string stored in a slot of the page that a global variable refers to. */
static void sra_in_page(int g_page, int index, const char *where)
{
	int prog[SRA_NR_VALUES];
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit_global(g_page);
		al_emit(PUSH, 1, index);
		al_emit(X_DUP, 1, 2);
		al_emit(X_REF, 1, 1);
		al_emit(DELETE, 0);
		sra_emit_value(v);
		sra_emit_store();
		for (int i = 0; i < 2; i++) {
			al_emit_global(g_page);
			al_emit(PUSH, 1, index);
			al_emit(X_REF, 1, 1);
			al_emit(CALLFUNC, 1, sra_sink1);
		}
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		char what[64];
		snprintf(what, sizeof what, "stored in %s", where);
		sra_check(v, prog[v], what, sra_values[v].text);
		sra_check_stored(v, heap[al_global_value(g_page)].page->values[index].i, where);
	}
}

static void sra7_member(void) { sra_setup(); sra_in_page(sra_g_obj, sra_member, "a member"); }
static void sra8_element(void) { sra_setup(); sra_in_page(sra_g_arr, 2, "an element"); }

static void sra9_library_argument(void)
{
	int contains[SRA_NR_VALUES], isexist[SRA_NR_VALUES];
	int lib = bu_lib("Array"), f = oa_fn("IsExist", 0);
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		contains[v] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit(PUSHGLOBALPAGE, 0);
		al_emit(PUSH, 1, sra_g_int);
		al_emit_global(sra_g_hay);
		sra_emit_value(v);
		sra_hll("String", "Contains", 2);
		al_emit(ASSIGN, 0);
		al_emit(POP, 0);
		al_emit(RETURN, 0);
		isexist[v] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit(PUSHGLOBALPAGE, 0);
		al_emit(PUSH, 1, sra_g_int);
		al_emit_global(sra_g_arr);
		sra_emit_value(v);
		al_emit(CALLHLL, 3, lib, f, 2);
		al_emit(ASSIGN, 0);
		al_emit(POP, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		heap[global_page_slot].page->values[sra_g_int].i = -1;
		sra_check(v, contains[v], "as String.Contains's argument", NULL);
		XC_CHECK(al_global_value(sra_g_int) == 1, "String.Contains of %s: %d, want 1", sra_values[v].name, al_global_value(sra_g_int));
		heap[global_page_slot].page->values[sra_g_int].i = -1;
		sra_check(v, isexist[v], "as Array.IsExist's argument", NULL);
		int want = v == SRA_SHARED;	/* the array has "green" */
		XC_CHECK(al_global_value(sra_g_int) == want, "Array.IsExist of %s: %d, want %d", sra_values[v].name, al_global_value(sra_g_int), want);
	}
}

static void sra10_joined(void)
{
	int join[SRA_NR_VALUES], equal[SRA_NR_VALUES];
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		join[v] = al_function(AIN_VOID, 0, 0, NULL);
		sra_emit_value(v);
		al_emit(S_PUSH, 1, sra_s_bar);
		al_emit(S_ADD, 0);
		al_emit(CALLFUNC, 1, sra_sink1);
		al_emit(RETURN, 0);
		equal[v] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit(PUSHGLOBALPAGE, 0);
		al_emit(PUSH, 1, sra_g_int);
		sra_emit_value(v);
		al_emit(S_PUSH, 1, al_string(sra_values[v].text));
		al_emit(S_EQUALE, 0);
		al_emit(ASSIGN, 0);
		al_emit(POP, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		char want[64];
		snprintf(want, sizeof want, "%s|", sra_values[v].text);
		sra_check(v, join[v], "joined with a string", want);
		heap[global_page_slot].page->values[sra_g_int].i = -1;
		sra_check(v, equal[v], "compared", NULL);
		XC_CHECK(al_global_value(sra_g_int) == 1, "%s == \"%s\": %d, want 1", sra_values[v].name, sra_values[v].text, al_global_value(sra_g_int));
	}
}

static void sra11_not_used(void)
{
	int prog[SRA_NR_VALUES];
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 0, NULL);
		sra_emit_value(v);
		al_emit(DELETE, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++)
		sra_check(v, prog[v], "not used", NULL);
}

static void sra12_appended(void)
{
	int prog[SRA_NR_VALUES];
	int lib = bu_lib("Array"), f = oa_fn("PushBack", 0);
	bool result = ain->libraries[lib].functions[f].return_type.data != AIN_VOID;
	sra_setup();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		prog[v] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit_global(sra_g_arr);
		sra_emit_value(v);
		al_emit(CALLHLL, 3, lib, f, 2);
		if (result)
			al_emit(POP, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	for (int v = 0; v < SRA_NR_VALUES; v++) {
		heap_unref(al_global_value(sra_g_arr));
		size_t before = live_slots();
		int arr = hp_array(AIN_ARRAY_STRING, -1), bad = 0;
		heap[global_page_slot].page->values[sra_g_arr].i = arr;
		al_run(prog[v], SRA_CALLS);
		struct page *p = heap[arr].page;
		for (int i = 0; p && i < p->nr_vars; i++)
			bad += strcmp(sra_text(p->values[i].i), sra_values[v].text) != 0;
		XC_CHECK(p && p->nr_vars == SRA_CALLS && !bad, "%s appended %d times: %d element(s), %d wrong", sra_values[v].name, SRA_CALLS,
			 p ? p->nr_vars : 0, bad);
		heap_unref(arr);
		heap[global_page_slot].page->values[sra_g_arr].i = -1;
		XC_CHECK(live_slots() == before, "%s appended %d times: %ld slot(s) are left after the array went", sra_values[v].name,
			 SRA_CALLS, (long)live_slots() - (long)before);
	}
	XC_CHECK(al_is(sra_word, "green", 1) && heap[sra_word].s, "after the arrays went the variable has %d reference(s), want 1", HEAP_REF(sra_word));
}

static int test_string_result_args(void)
{
	static const struct xc_case cases[] = {
		{ "SR1", sra1_function }, { "SR2", sra2_function_more }, { "SR3", sra3_method }, { "SR4", sra4_method_more },
		{ "SR5", sra5_variable }, { "SR6", sra6_s_assign }, { "SR7", sra7_member }, { "SR8", sra8_element },
		{ "SR9", sra9_library_argument }, { "SR10", sra10_joined }, { "SR11", sra11_not_used }, { "SR12", sra12_appended },
	};
	return xc_run("STRING-RESULT-ARGS", cases, sizeof cases / sizeof *cases, 120);
}
