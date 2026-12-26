/* delegate-values: the arguments a delegate call is handed over (a string, a
 * struct, an array, a delegate by value) belong to the call as a whole.
 *
 * Original (static disassembly): the DG_CALL handler 0x66dce0 copies each such
 * argument before it enters a handler (0x6722e0), whose local page releases
 * its copy, and releases the arguments themselves when there is no further
 * entry (0x672490). The bytecode hands over a value with a reference of its
 * own (A_REF, a string expression, a function's result).
 *
 * This VM moved the value into the first handler's page and only popped it at
 * the end: with no entry it was never released, and with two or more the first
 * handler's return released it, so the next one read a freed slot and released
 * it again.
 *
 *   DV1  Each of the five kinds (a string; a struct of plain numbers, which
 *        A_REF copies; a struct with a string, which it shares; an array of
 *        ints; a delegate) with 0, 1, 2 and 3 handlers: each handler reads
 *        what the caller passed, a handler that changes its copy changes
 *        nobody else's, the caller's variable keeps its value and its one
 *        reference (the text of the string its one too), and DV_CALLS calls
 *        leave no slot.
 *   DV2  Two arguments, a string expression and a struct, with a result: the
 *        last handler's result arrives, and nothing is left with 0 to 3
 *        handlers.
 *   DV3  A real setter that raises an event with a struct by value, nobody
 *        listening: no slot is left.
 *   DV4  A handler that was running when an image was written: the call an
 *        earlier build had begun has one reference for the string on the stack
 *        and in the handler's page; it is released once, not twice. One this
 *        build had begun has two, and both are released.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define DV_CALLS 20

/* a delegate of the AIN: ret (types...) */
static int dv_delegate(enum ain_data_type ret, int n, const enum ain_data_type *types)
{
	for (int d = 0; d < ain->nr_delegates; d++) {
		struct ain_function_type *t = &ain->delegates[d];
		bool same = t->return_type.data == ret && t->nr_arguments == n;
		for (int i = 0; same && i < n; i++)
			same = t->variables[i].type.data == types[i];
		if (same)
			return d;
	}
	xc_env_fail("a delegate with these arguments");
	return -1;
}

static void dv_set(int g, int slot)
{
	int *v = &heap[global_page_slot].page->values[g].i;
	if (*v > 1)
		heap_unref(*v);
	*v = slot;
}

/* a delegate with the first n of these functions, for no object */
static int dv_entries(const int *fns, int n)
{
	struct page *p = alloc_page(DELEGATE_PAGE, 0, 3 * n);
	for (int i = 0; i < n; i++) {
		p->values[i * 3].i = -1;
		p->values[i * 3 + 1].i = fns[i];
		p->values[i * 3 + 2].i = 0;
	}
	return heap_alloc_page(p);
}

/* the call as the bytecode has it: DG_CALLBEGIN; again: DG_CALL end; JUMP again; end: */
static void dv_emit_call(int dg)
{
	al_emit(DG_CALLBEGIN, 1, dg);
	int again = (int)ain->code_size + al_len;
	al_emit(DG_CALL, 2, dg, again + 2 + 8 + 2 + 4);
	al_emit(JUMP, 1, again);
}

/* n = n * 10 + (a number the caller of this emits), between the two calls */
static void dv_emit_count(int g)
{
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g);
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g);
	al_emit(REF, 0);
	al_emit(PUSH, 1, 10);
	al_emit(MUL, 0);
}

static void dv_emit_counted(void)
{
	al_emit(ADD, 0);
	al_emit(ASSIGN, 0);
	al_emit(POP, 0);
}

static void dv_emit_arg(int v)
{
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, v);
	al_emit(X_REF, 1, 1);
}

/* value.member = text, as a statement */
static void dv_emit_text(int v, int m, int text)
{
	if (m >= 0) {
		dv_emit_arg(v);
		al_emit(PUSH, 1, m);
	} else {
		al_emit(PUSHLOCALPAGE, 0);
		al_emit(PUSH, 1, v);
	}
	al_emit(S_PUSH, 1, text);
	al_emit(S_ASSIGN, 0);
	al_emit(DELETE, 0);
}

/* out += the string argument v (or its member m) + "," */
static void dv_emit_note(int g_out, int v, int m, int s_comma)
{
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g_out);
	dv_emit_arg(v);
	if (m >= 0) {
		al_emit(PUSH, 1, m);
		al_emit(X_REF, 1, 1);
	}
	al_emit(A_REF, 0);
	al_emit(S_PUSH, 1, s_comma);
	al_emit(S_ADD, 0);
	al_emit(S_PLUSA2, 0);
	al_emit(DELETE, 0);
}

static int dv_plain_struct(void)
{
	for (int i = 0; i < ain->nr_structures; i++) {
		struct ain_struct *s = &ain->structures[i];
		if (s->nr_members < 2 || s->nr_members > 4 || s->constructor > 0 || s->destructor > 0)
			continue;
		bool ints = true;
		for (int m = 0; m < s->nr_members; m++)
			ints &= s->members[m].type.data == AIN_INT;
		if (ints)
			return i;
	}
	return hp_struct("CASColor");
}

enum dv_kind { DV_STRING, DV_PLAIN, DV_SHARED, DV_ARRAY, DV_DELEGATE, DV_KINDS };

static void dv1_kinds(void)
{
	static const char *const names[] = { "string", "struct of numbers", "struct with a string", "array", "delegate" };
	static const enum ain_data_type types[] = { AIN_STRING, AIN_STRUCT, AIN_STRUCT, AIN_ARRAY, AIN_DELEGATE };
	int g_dg = al_global(AIN_DELEGATE, -1), g_out = al_global(AIN_STRING, -1), g_n = al_global(AIN_INT, 0);
	int g_arg[DV_KINDS], fns[DV_KINDS][3], call[DV_KINDS], member = -1;
	int s_changed = al_string("changed"), s_comma = al_string(",");
	int shared = al_object("text", &member);
	for (int k = 0; k < DV_KINDS; k++) {
		int dg = dv_delegate(AIN_VOID, 1, &types[k]);
		g_arg[k] = al_global(types[k], -1);
		for (int h = 0; h < 3; h++) {
			fns[k][h] = al_function(AIN_VOID, 1, 1, &types[k]);
			switch (k) {
			case DV_STRING:
				dv_emit_note(g_out, 0, -1, s_comma);
				dv_emit_text(0, -1, s_changed);
				break;
			case DV_SHARED:
				/* shared by design (A_REF): read only */
				dv_emit_note(g_out, 0, member, s_comma);
				break;
			case DV_PLAIN:
			case DV_ARRAY:
				dv_emit_count(g_n);
				dv_emit_arg(0);
				al_emit(PUSH, 1, 1);
				al_emit(REF, 0);
				dv_emit_counted();
				dv_emit_arg(0);
				al_emit(PUSH, 1, 1);
				al_emit(PUSH, 1, 9);
				al_emit(ASSIGN, 0);
				al_emit(POP, 0);
				break;
			default:
				dv_emit_count(g_n);
				dv_emit_arg(0);
				al_emit(DG_NUMOF, 0);
				dv_emit_counted();
				al_emit(PUSHLOCALPAGE, 0);
				al_emit(PUSH, 1, 0);
				al_emit(DG_CLEAR, 0);
				break;
			}
			al_emit(RETURN, 0);
		}
		call[k] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit_global(g_dg);
		al_emit_global(g_arg[k]);
		al_emit(A_REF, 0);
		dv_emit_call(dg);
		al_emit(RETURN, 0);
	}
	al_commit();
	dv_set(g_out, sf_str("", 0));
	dv_set(g_arg[DV_STRING], sf_str("text", -1));
	int plain = alloc_struct(dv_plain_struct());
	heap[plain].page->values[1].i = 4;
	dv_set(g_arg[DV_PLAIN], plain);
	dv_set(g_arg[DV_SHARED], shared);
	union vm_value dim = { .i = 3 };
	int arr = heap_alloc_page(alloc_array(1, &dim, AIN_ARRAY_INT, -1, false));
	heap[arr].page->values[1].i = 4;
	dv_set(g_arg[DV_ARRAY], arr);
	dv_set(g_arg[DV_DELEGATE], dv_entries(fns[DV_STRING], 3));
	xc_ready();
	static const char *const texts[] = { "", "text,", "text,text,", "text,text,text," };
	static const int numbers[] = { 0, 4, 44, 444 }, counts[] = { 0, 3, 33, 333 };
	for (int k = 0; k < DV_KINDS; k++) {
		for (int n = 0; n <= 3; n++) {
			dv_set(g_dg, dv_entries(fns[k], n));
			dv_set(g_out, sf_str("", 0));
			heap[global_page_slot].page->values[g_n].i = 0;
			al_run(call[k], 1);
			bool text = k == DV_STRING || k == DV_SHARED;
			int want = text ? 0 : k == DV_DELEGATE ? counts[n] : numbers[n];
			XC_CHECK(!strcmp(sra_text(al_global_value(g_out)), text ? texts[n] : "") && al_global_value(g_n) == want,
				 "a %s, %d handler(s): they read \"%s\" and %d", names[k], n, sra_text(al_global_value(g_out)),
				 al_global_value(g_n));
			long left = 0;
			for (int i = 0; i < DV_CALLS; i++) {
				dv_set(g_out, sf_str("", 0));
				heap[global_page_slot].page->values[g_n].i = 0;
				left += al_run(call[k], 1);
			}
			XC_CHECK(left == 0, "a %s, %d handler(s): %d calls left %ld slot(s)", names[k], n, DV_CALLS, left);
			int a = al_global_value(g_arg[k]);
			XC_CHECK(HEAP_REF(a) == 1, "a %s, %d handler(s): the caller's variable has %d references, want 1", names[k], n,
				 HEAP_REF(a));
			if (k == DV_STRING)
				XC_CHECK(heap[a].s->ref == 1, "a %s, %d handler(s): its text has %d references, want 1", names[k], n,
					 (int)heap[a].s->ref);
		}
	}
	XC_CHECK(!strcmp(sra_text(al_global_value(g_arg[DV_STRING])), "text") && heap[plain].page->values[1].i == 4
		 && heap[arr].page->values[1].i == 4 && delegate_numof(heap[al_global_value(g_arg[DV_DELEGATE])].page) == 3,
		 "a handler changed the caller's variable");
}

static void dv2_result(void)
{
	static const enum ain_data_type types[] = { AIN_STRING, AIN_STRUCT };
	int dg = dv_delegate(AIN_VOID, 2, types);
	int g_dg = al_global(AIN_DELEGATE, -1), g_out = al_global(AIN_STRING, -1), g_arg = al_global(AIN_STRUCT, -1);
	int g_bool = al_global(AIN_DELEGATE, -1), g_res = al_global(AIN_INT, 0);
	int s_a = al_string("a"), s_b = al_string("b"), s_comma = al_string(",");
	int fns[3], asks[3];
	static const enum ain_data_type one[] = { AIN_STRING };
	int ask = dv_delegate(AIN_BOOL, 1, one);
	for (int h = 0; h < 3; h++) {
		fns[h] = al_function(AIN_VOID, 2, 2, types);
		dv_emit_note(g_out, 0, -1, s_comma);
		al_emit(RETURN, 0);
		asks[h] = al_function(AIN_BOOL, 1, 1, one);
		dv_emit_note(g_out, 0, -1, s_comma);
		al_emit(PUSH, 1, h != 1);
		al_emit(RETURN, 0);
	}
	int call = al_function(AIN_VOID, 0, 0, NULL);
	al_emit_global(g_dg);
	al_emit(S_PUSH, 1, s_a);
	al_emit(S_PUSH, 1, s_b);
	al_emit(S_ADD, 0);
	al_emit_global(g_arg);
	al_emit(A_REF, 0);
	dv_emit_call(dg);
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g_res);
	al_emit_global(g_bool);
	al_emit(S_PUSH, 1, s_b);
	dv_emit_call(ask);
	al_emit(ASSIGN, 0);
	al_emit(POP, 0);
	al_emit(RETURN, 0);
	al_commit();
	dv_set(g_arg, alloc_struct(dv_plain_struct()));
	xc_ready();
	static const char *const texts[] = { "", "ab,b,", "ab,ab,b,b,", "ab,ab,ab,b,b,b," };
	for (int n = 0; n <= 3; n++) {
		dv_set(g_dg, dv_entries(fns, n));
		dv_set(g_bool, dv_entries(asks, n));
		long left = 0;
		for (int i = 0; i < DV_CALLS; i++) {
			dv_set(g_out, sf_str("", 0));
			heap[global_page_slot].page->values[g_res].i = -7;
			left += al_run(call, 1);
		}
		XC_CHECK(!strcmp(sra_text(al_global_value(g_out)), texts[n]), "%d handler(s): they read \"%s\"", n,
			 sra_text(al_global_value(g_out)));
		XC_CHECK(al_global_value(g_res) == (n == 1 || n == 3), "%d handler(s): the result is %d", n, al_global_value(g_res));
		XC_CHECK(left == 0, "%d handler(s): %d calls left %ld slot(s)", n, DV_CALLS, left);
	}
}

static void dv3_setter(void)
{
	int no = hp_struct("FrameInfoEnemyPosition"), set = hp_fn("FrameInfoEnemyPosition@X::set", 1);
	xc_ready();
	int obj = alloc_struct(no);
	om_call(ain->structures[no].constructor, obj, 0, NULL);
	size_t before = 0;
	for (int i = 0; i < DV_CALLS + 2; i++) {
		if (i == 2)
			before = live_slots();
		union vm_value x = { .f = i };
		om_call(set, obj, 1, &x.i);
	}
	XC_CHECK(live_slots() == before, "%d calls of the setter left %ld slot(s)", DV_CALLS, (long)live_slots() - (long)before);
}

/* What a frame read back from an image looks like, for the handler dv_fno,
 * where it starts; dv_earlier: as the build before this one had called it. */
static int dv_fno = -1, dv_seen;
static bool dv_earlier;
static void delegate_values_probe_step(void)
{
	if (dv_fno < 0 || !call_stack_ptr || call_stack[call_stack_ptr - 1].fno != dv_fno
	    || instr_ptr != ain->functions[dv_fno].address)
		return;
	struct function_call *f = &call_stack[call_stack_ptr - 1];
	dv_seen++;
	if (dv_earlier) {
		union vm_value *own = &heap[f->page_slot].page->values[0];
		int handed = stack[f->base_sp - 3].i;
		if (own->i != handed)
			heap_unref(own->i);
		own->i = handed;
	}
	f->base_sp = 0;
	f->resumed = true;
}

static void dv4_read_back(void)
{
	static const enum ain_data_type one[] = { AIN_STRING };
	int dg = dv_delegate(AIN_VOID, 1, one);
	int g_dg = al_global(AIN_DELEGATE, -1), g_out = al_global(AIN_STRING, -1), g_arg = al_global(AIN_STRING, -1);
	int s_comma = al_string(",");
	int fn = al_function(AIN_VOID, 1, 1, one);
	dv_emit_note(g_out, 0, -1, s_comma);
	al_emit(RETURN, 0);
	int call = al_function(AIN_VOID, 0, 0, NULL);
	al_emit_global(g_dg);
	al_emit_global(g_arg);
	al_emit(A_REF, 0);
	dv_emit_call(dg);
	al_emit(RETURN, 0);
	al_commit();
	dv_set(g_arg, sf_str("text", -1));
	dv_set(g_dg, dv_entries(&fn, 1));
	xc_ready();
	for (int e = 0; e < 2; e++) {
		dv_earlier = e;
		dv_fno = fn;
		dv_seen = 0;
		long left = 0;
		for (int i = 0; i < DV_CALLS; i++) {
			dv_set(g_out, sf_str("", 0));
			left += al_run(call, 1);
		}
		dv_fno = -1;
		XC_CHECK(dv_seen == DV_CALLS && !strcmp(sra_text(al_global_value(g_out)), "text,"), "the handler ran %d time(s) and read \"%s\"",
			 dv_seen, sra_text(al_global_value(g_out)));
		XC_CHECK(left == 0, "%d calls begun by %s build left %ld slot(s)", DV_CALLS, e ? "an earlier" : "this", left);
	}
}

static int test_delegate_values(void)
{
	static const struct xc_case cases[] = {
		{ "DV1", dv1_kinds }, { "DV2", dv2_result }, { "DV3", dv3_setter }, { "DV4", dv4_read_back },
	};
	return xc_run("DELEGATE-VALUES", cases, sizeof cases / sizeof *cases, 120);
}
