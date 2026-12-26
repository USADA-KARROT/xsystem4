/* first-store: the first value stored in a member or a local variable takes
 * the place of nothing.
 *
 * Original (static disassembly): the members of a new object and the
 * variables of a call get their first values from 0x656b10: a string, a
 * struct, a delegate and an array are -1 (0x656b82), a wrap is -1 with zeros
 * behind it (0x6569b8), an option -1 with the number of its layers behind it
 * (0x656a44). X_ASSIGN (0x66f080) and X_A_INIT store over what is there and
 * release nothing, and the first store in a constructor or a function often
 * has no DELETE before it.
 *
 * This VM made an object for every wrap<struct> member of a new object, with
 * those of its members in turn, and an empty string or an empty slot for a
 * string, array or option local. The first store left them behind.
 *
 *   FS1  Every struct of the AIN: a new object is one object. No wrap member
 *        holds anything, no other object was made, and an array member still
 *        has its own empty page.
 *   FS2  Five of the game's objects, made by NEW with their own constructor
 *        and released, FS_CALLS times each: no slot is left.
 *   FS3  Real functions whose first store in a local has no DELETE: a string
 *        (the setter of a picture layer's name) and an option (that of an
 *        easing's first argument): FS_CALLS calls leave no slot.
 *   FS4  The same with small programs, for a string, an array (X_A_INIT and
 *        X_ASSIGN) and an option of a string: the values arrive, FS_CALLS
 *        calls leave no slot. A function that returns before it stored
 *        anything leaves none either.
 *   FS5  An unset local under DELETE, A_REF, SP_INC and the store that ends a
 *        scope: nothing is made in its place and nothing is left. += and -=
 *        on the events of an unset wrap member make nothing in its place
 *        either (the handlers it was given have no holder and stay; no
 *        constructor of the game ends with such a member unset).
 *   FS6  Version 13: the locals are the empty string and the empty slots
 *        variable_initval makes.
 * Exit code 1 is a failed check, 2 the environment.
 */

#define FS_CALLS 50

static long fs_struct_pages(void)
{
	long n = 0;
	for (size_t i = 2; i < heap_size; i++)
		n += HEAP_REF(i) > 0 && heap[i].type == VM_PAGE && heap[i].page && heap[i].page->type == STRUCT_PAGE;
	return n;
}

static void fs1_objects(void)
{
	xc_ready();
	int wraps = 0, held = 0, more = 0, arrays = 0, no_page = 0;
	for (int no = 0; no < ain->nr_structures; no++) {
		struct ain_struct *s = &ain->structures[no];
		long before = no % 16 ? 0 : fs_struct_pages();
		size_t live = live_slots();
		int obj = alloc_struct(no), own = 0;
		struct page *p = heap[obj].page;
		for (int m = 0; m < s->nr_members; m++) {
			int v = p->values[m].i;
			if (s->members[m].type.data == AIN_WRAP) {
				wraps++;
				held += v != -1;
			} else if (v > 1 && heap_index_valid(v) && heap[v].page && heap[v].page->type == ARRAY_PAGE) {
				own++;
			}
			switch (s->members[m].type.data) {
			case AIN_ARRAY_TYPE:
			case AIN_ARRAY:
				arrays++;
				no_page += !(v > 1 && heap_index_valid(v) && heap[v].page && heap[v].page->nr_vars == 0);
				break;
			default:
				break;
			}
		}
		more += live_slots() != live + 1 + own;
		if (no % 16 == 0)
			more += fs_struct_pages() != before + 1;
		/* not released: it was not constructed, and its destructor is script code */
	}
	printf("  %d structs, %d wrap members, %d array members\n", ain->nr_structures, wraps, arrays);
	XC_CHECK(wraps > 576 && arrays > 0, "%d wrap members and %d array members: not the AIN this case is for", wraps, arrays);
	XC_CHECK(held == 0, "%d of %d wrap members of new objects hold something", held, wraps);
	XC_CHECK(more == 0, "%d of %d new objects came with other objects", more, ain->nr_structures);
	XC_CHECK(no_page == 0, "%d of %d array members have no empty page", no_page, arrays);
}

static void fs2_constructed(void)
{
	static const char *const names[] = { "AdvStand", "CASTaskParts", "MapPlayerUnitView", "SystemContext", "WorkResultScreen" };
	enum { N = sizeof names / sizeof *names };
	int prog[N];
	gi_startup();
	for (int i = 0; i < N; i++) {
		int no = hp_struct(names[i]), ctor = ain->structures[no].constructor;
		if (ctor <= 0 || ain->functions[ctor].nr_args != 0)
			xc_env_fail("a constructor without arguments");
		prog[i] = al_function(AIN_VOID, 0, 0, NULL);
		al_emit(NEW, 2, no, ctor);
		al_emit(DELETE, 0);
		al_emit(RETURN, 0);
	}
	al_commit();
	xc_ready();
	probe_step_budget = total_steps + 50000000;
	for (int i = 0; i < N; i++) {
		al_run(prog[i], 3);
		long left = al_run(prog[i], FS_CALLS);
		XC_CHECK(left == 0, "%d new objects of %s left %ld slot(s)", FS_CALLS, names[i], left);
	}
}

static void fs3_real_locals(void)
{
	int objs[2] = { hp_struct("FrameInfoCgLayer"), hp_struct("Motion::EasingParam") };
	int fns[2] = { hp_fn("FrameInfoCgLayer@CgName::set", 1), hp_fn("Motion::EasingParam@ArgStart::set", 2) };
	xc_ready();
	int name = sf_str("name", -1);
	for (int k = 0; k < 2; k++) {
		objs[k] = alloc_struct(objs[k]);
		if (!k)
			heap[objs[k]].page->values[0].i = sf_str("", 0);	/* m_cgName, set by its constructor */
		size_t before = 0;
		for (int i = 0; i < FS_CALLS + 2; i++) {
			if (i == 2)
				before = live_slots();
			om_call(fns[k], objs[k], k ? 2 : 1, k ? (int[]){ -1, 1 } : (int[]){ name });
		}
		XC_CHECK(live_slots() == before, "%d calls of %s left %ld slot(s)", FS_CALLS, ain->functions[fns[k]].name,
			 (long)live_slots() - (long)before);
	}
	XC_CHECK(HEAP_REF(name) == 1, "the string given has %d references, want 1", HEAP_REF(name));
}

static void fs4_programs(void)
{
	static struct ain_type string_elem = { .data = AIN_STRING, .struc = -1 };
	static const enum ain_data_type types[] = { AIN_STRING, AIN_ARRAY, AIN_OPTION, AIN_VOID, AIN_INT };
	int g_str = al_global(AIN_STRING, -1), g_n = al_global(AIN_INT, 0), g_stop = al_global(AIN_INT, 1);
	int s_a = al_string("red"), s_b = al_string("green");
	int fno = al_function(AIN_VOID, 0, 5, types);
	ain->functions[fno].vars[1].type.array_type = &string_elem;
	ain->functions[fno].vars[1].type.rank = 1;
	ain->functions[fno].vars[2].type.array_type = &string_elem;
	/* if (stop) return; */
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g_stop);
	al_emit(REF, 0);
	uint32_t body = ain->code_size + al_len + 2 + 4 + 2;
	al_emit(IFZ, 1, body);
	al_emit(RETURN, 0);
	/* string s = "red"; */
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, 0);
	al_emit(S_PUSH, 1, s_a);
	al_emit(X_ASSIGN, 1, 1);
	al_emit(POP, 0);
	/* array<string> a = ["red", "green"]; */
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, 1);
	al_emit(PUSH, 1, 2);
	al_emit(X_A_INIT, 1, 0);
	al_emit(PUSH, 1, 0);
	al_emit(S_PUSH, 1, s_a);
	al_emit(S_PUSH, 1, s_b);
	al_emit(X_ASSIGN, 1, 2);
	al_emit(POP, 0);
	al_emit(POP, 0);
	/* option<string> o = "green"; */
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, 2);
	al_emit(S_PUSH, 1, s_b);
	al_emit(PUSH, 1, 0);
	al_emit(X_ASSIGN, 1, 2);
	al_emit(POP, 0);
	al_emit(POP, 0);
	/* out = s + o; */
	sra_emit_target(g_str);
	for (int i = 0; i < 2; i++) {
		al_emit(PUSHLOCALPAGE, 0);
		al_emit(PUSH, 1, i * 2);
		al_emit(X_REF, 1, 1);
		al_emit(A_REF, 0);
	}
	al_emit(S_ADD, 0);
	sra_emit_store();
	/* n = Numof(a); */
	al_emit(PUSHGLOBALPAGE, 0);
	al_emit(PUSH, 1, g_n);
	al_emit(PUSHLOCALPAGE, 0);
	al_emit(PUSH, 1, 1);
	al_emit(X_REF, 1, 1);
	al_emit(X_A_SIZE, 0);
	al_emit(ASSIGN, 0);
	al_emit(POP, 0);
	al_emit(RETURN, 0);
	al_commit();
	xc_ready();
	long left = al_run(fno, FS_CALLS);
	XC_CHECK(left == 0, "%d calls that return before a store left %ld slot(s)", FS_CALLS, left);
	heap[global_page_slot].page->values[g_stop].i = 0;
	al_run(fno, 1);
	left = al_run(fno, FS_CALLS);
	XC_CHECK(left == 0, "%d calls left %ld slot(s)", FS_CALLS, left);
	XC_CHECK(!strcmp(sra_text(al_global_value(g_str)), "redgreen") && al_global_value(g_n) == 2, "the locals held \"%s\" and %d element(s)",
		 sra_text(al_global_value(g_str)), al_global_value(g_n));
}

static void fs5_unset(void)
{
	static const enum ain_data_type types[] = { AIN_STRING, AIN_ARRAY, AIN_WRAP, AIN_VOID, AIN_OPTION, AIN_VOID };
	int buff = hp_struct("BuffIconCollection"), erase = hp_fn("BuffIconCollection@UnregisterEvents", 0);
	int reg = hp_fn("BuffIconCollection@RegisterEvents", 0), m_buff = hp_member(buff, "m_buff");
	int fno = al_function(AIN_VOID, 0, 6, types);
	for (int v = 0; v < 5; v += v == 2 ? 2 : 1) {
		/* v; A_REF; released: a copy of nothing */
		al_emit(PUSHLOCALPAGE, 0);
		al_emit(PUSH, 1, v);
		al_emit(X_REF, 1, 1);
		al_emit(X_DUP, 1, 1);
		al_emit(SP_INC, 0);
		al_emit(DELETE, 0);
		/* v = none, the way a scope's end writes it */
		al_emit(PUSHLOCALPAGE, 0);
		al_emit(PUSH, 1, v);
		al_emit(X_DUP, 1, 2);
		al_emit(X_REF, 1, 1);
		al_emit(DELETE, 0);
		al_emit(PUSH, 1, -1);
		al_emit(X_ASSIGN, 1, 1);
		al_emit(POP, 0);
	}
	al_emit(RETURN, 0);
	al_commit();
	xc_ready();
	long left = al_run(fno, FS_CALLS);
	XC_CHECK(left == 0, "%d calls that release unset locals left %ld slot(s)", FS_CALLS, left);
	int obj = alloc_struct(buff);
	size_t before = live_slots();
	for (int i = 0; i < FS_CALLS; i++) {
		call_method0(erase, obj);
		call_method0(reg, obj);
	}
	XC_CHECK(heap[obj].page->values[m_buff].i == -1, "handlers for the events of an unset wrap made it %d",
		 heap[obj].page->values[m_buff].i);
	printf("  %d rounds of += and -= on the events of an unset wrap: %+ld slot(s)\n", FS_CALLS, (long)live_slots() - (long)before);
}

static void fs6_legacy(void)
{
	static const struct { enum ain_data_type type; const char *name; bool string; } t[] = {
		{ AIN_STRING, "string", true }, { AIN_ARRAY_INT, "array", false }, { AIN_ARRAY_STRING, "array", false },
	};
	xc_ready();
	for (int v = 11; v <= 14; v++) {
		ain->version = v;
		for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
			struct ain_type type = { .data = t[i].type, .struc = -1, .rank = 1 };
			int s = local_initval(&type).i;
			bool made = s > 1 && heap_index_valid(s) && (heap[s].type == VM_STRING) == t[i].string;
			XC_CHECK(v < 14 ? made : s == -1, "version %d: a local %s starts as %d", v, t[i].name, s);
		}
	}
	ain->version = 14;
}

static int test_first_store(void)
{
	static const struct xc_case cases[] = {
		{ "FS1", fs1_objects }, { "FS2", fs2_constructed }, { "FS3", fs3_real_locals }, { "FS4", fs4_programs },
		{ "FS5", fs5_unset }, { "FS6", fs6_legacy },
	};
	return xc_run("FIRST-STORE", cases, sizeof cases / sizeof *cases, 120);
}
