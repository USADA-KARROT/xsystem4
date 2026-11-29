/* struct-assign-share: a v14 struct copied whole (SR_ASSIGN ->
 * heap_struct_assign -> copy_page, also the copy for a member that is -1, and
 * the older Array.Fill path that copies a value struct with vm_copy) shares
 * what a wrap or an interface member holds, as the original does.
 *
 * Original (static disassembly of the executable of the release this port
 * runs; never run). SR_ASSIGN (0x4e -> 0x66f650) assigns the source object
 * into the destination object member by member (0x681820 -> 0x656d60 for
 * each member, slot counts 0x653420 and 0x6537e0):
 *   - wrap, interface and the other reference types (0x656f7c): the slots
 *     are moved, the new object retained and the old one released: shared.
 *     An interface and a wrap of an interface wrap take two slots; only the
 *     first (the object) is retained and released, the second (a vtable
 *     offset) is moved;
 *   - option (0x656da8..0x656e35): the flag (the last slot) is moved; with
 *     a value the payload follows the rule of its declared inner type, so an
 *     option of a wrap or an interface is shared too; without a value the
 *     destination's payload is released and set to -1;
 *   - array (0x656f45 -> 0x67ffb0): the destination's own array is emptied
 *     first, then each element is assigned (0x6801d0 -> 0x656d60): a wrap or
 *     interface element is shared, a struct element is a new object;
 *   - a nested struct value, an option of a struct, a delegate and a string
 *     are written into the destination's own objects (not changed here).
 * This VM copies the whole page instead (copy_page), and before the change
 * vm_copy copied the object a wrap or interface member holds as a new page.
 * The battle script assigns a whole ActionResult into the target's result
 * when a recovery item is used (its first member, wrap<BattlePlayer>
 * m_target, is the unit that is to be healed); the copy made m_target a copy
 * of that unit, ActionResult@ApplyDamage healed the copy and the unit kept
 * its HP. A skill writes its values into the target's existing result with
 * setters and the map applies an item to the Player directly: both healed.
 *
 * Port strategy the expectations allow for: the page copy stays (the member
 * by member assignment in place is a later change), so nested struct values,
 * an option of a struct, delegates and strings are still new objects; only
 * wrap (not of a string: struct-assign-string covers those), interface,
 * interface wrap and an option of one of them share the object and retain it
 * once more, and a member declared as an array of wraps or interfaces (or of
 * options of them, on a page that records the element layout) gets a new
 * array page with the same elements, each retained once more. By the
 * slot the payload holds: 0 or below is moved; a live page slot (also one
 * without a page) is shared; anything else goes to vm_copy as before (a
 * handle that is not live is moved and not retained, a live string slot gets
 * a new string). heap_struct_assign makes the new page before it releases the
 * destination's old one, as the original retains the new value before it
 * releases the old (0x656f7c). Before v14 nothing changes.
 *
 * Cases (each in its own fork; "before" = with the engine files of the
 * parent):
 *   SH1  The smallest failing case: ActionResult A (m_target Q) assigned from
 *        B (m_target P): A's m_target is P itself, P retained once more, Q
 *        released once, no BattlePlayer page made; after A goes P is back.
 *        Fails before (a new BattlePlayer page).
 *   SH2  Both hold P: P after the assignment, its count unchanged. Fails
 *        before.
 *   SH3  The destination's m_target is -1: P retained once. Fails before.
 *   SH4  The source's m_target is -1: the destination's is -1, its old object
 *        released once.
 *   SH5  The source's payload is a handle that is not live (a released slot,
 *        and the first one beyond the heap, heap_size, only compared as a
 *        number; the heap is reserved far beyond its size, so reading that
 *        entry would not be caught by the sanitizer): moved as
 *        it is, not retained, no slot made; a live string slot: a new string
 *        with the same text (the string rule of vm_copy); a live page slot
 *        without a page: shared and retained once. The last fails before.
 *   SH6  An interface member: the object shared and retained once, the
 *        second slot moved. Fails before.
 *   SH7  wrap<iwrap<I>> (BattlePlayer.m_player): two slots moved, only the
 *        first retained (a live slot number in the second keeps its count).
 *        Fails before.
 *   SH8  option<wrap<struct>>: a value over none, a value over another value,
 *        none over a value: the flag moved, the payload shared, the old one
 *        released once. The first two fail before.
 *   SH9  BuffResult.m_buffs (array<wrap<BuffEffect>>) with two objects over
 *        one with another: the destination gets a new array page holding the
 *        same two objects, each retained once more; its old array released
 *        once (the case holds one more reference of it during the assignment,
 *        so the slot cannot be reused, then lets it go: the old object is
 *        released once). Fails before (new objects).
 *   SH10 ActionResult with a BuffResult value member: that member is a new
 *        BuffResult page (nested values are still copied), its m_buffs holds
 *        the source's object. Fails before.
 *   SH11 What stays a copy: an option<struct> payload, a nested
 *        array<array<...>>, a delegate member, an array of struct values, an
 *        array of strings: new objects as before, the source's unchanged.
 *   SH12 The source is reachable only through the destination (a struct whose
 *        member holds another object of its own struct, the only holder of
 *        it): the assignment completes, the destination holds what the source
 *        held. Fails before (the source was released before it was copied).
 *   SH13 The version guard: with ain->version 13, heap_struct_assign of
 *        ActionResult copies m_target as a new page, as before the change;
 *        and the SH12 assignment keeps the order it had (the destination's
 *        old page released first, so the destination has no page after it:
 *        pinned only to see heap_struct_assign's guard, not wanted as such).
 *   SH14 500 assignments from two sources in turn, then the objects go: the
 *        live slot count does not grow, the destination holds the last
 *        source's object, the counts come back. Fails before (identity).
 *   SH15 Array.Fill on an array of a value struct the in-place assignment
 *        does not handle (it has an option<wrap<struct>> member): each
 *        element's payload is the value's object, retained once per element.
 *        Fails before.
 *   SH16 A member declared as an array of option<wrap<struct>>, its page
 *        with the element layout (two slots: the payload, the flag): a new
 *        array page with the same layout, a value element's object shared and
 *        retained once more, the flags moved, the old array released once.
 *        Fails before. The same member with a page that does not record the
 *        layout: copied as before (the element is a new object). A member
 *        declared as an array of interfaces with the layout (object, vtable
 *        offset): the object shared, the offset (a live slot number) moved and
 *        not retained.
 *   SH17 A member declared as an array of wraps that holds a typed array page
 *        (an int array whose element is a live page slot number): copied as
 *        before, the number moved and not retained.
 *   SH18 Array.Copy, the older path (array_copy -> vm_copy), on the arrays of
 *        SH15: the element's payload is the source's object, retained once
 *        more. Fails before.
 *   SH19 Printed only: S assigned from T whose member holds S (so S then holds
 *        itself), then S assigned from U: the count S would have if the
 *        release of its old member were not lost while its old page is taken
 *        apart (its count is 0 then), and the count it has.
 *   SB1  Bytecode, ActionResult@Buff::set (an SR_ASSIGN into the result's
 *        BuffResult member, the skill's buff path): the member keeps its
 *        object and holds the given BuffEffect, retained once more. Fails
 *        before.
 *   SB2  The same setter into a result whose member is -1 (SR_ASSIGN's branch
 *        for a member without an object): a new BuffResult holding the given
 *        BuffEffect. Fails before.
 *   SB3  Bytecode, StatusEffectFrameCreator@0 (an SR_ASSIGN of a
 *        FrameInfoCollection value): the creator's collection holds the
 *        source's two FrameInfo objects in its frame cache, each retained once
 *        more; its other members are its own. Fails before.
 *   With an engine image named by XS4_SHARE_IMAGE (copied into the case's
 *   folder and read from there, with the game's EX file from XS4_GAME); the
 *   battle is made by the script (LocalGame@CreateBattleContext with no
 *   enemies), the items are found in the script's item list by what
 *   PlayerItemUsingContext computes for them (no item is named here), and the
 *   units on the player's side are set to half HP, no MP and no VP before
 *   each use. Without
 *   the variable these cases are not in the case list: the mode's first line
 *   says so, and its last line counts the cases that ran.
 *   SB4  ItemAction@0 with an item of type 0 that restores HP (the path a
 *        battle takes for it, ItemAction@CreateTargets), used by the first
 *        unit from which it reaches a target, then ActionResult@Apply on
 *        every target: each target's result targets the unit itself and its
 *        HP (read through its Player) rises by the result's Hp, held to the
 *        maximum. Fails before: the HP stays while the result's Hp (printed)
 *        is not 0. When the result targets another object, that object's
 *        Player's value before and after Apply is printed too.
 *   SB5  The same with an item that restores MP. Fails before.
 *   SB6  The same with an item that restores VP (added with the buffs'
 *        ratio: checked to rise only). Fails before.
 *   SB7  An item the script calls a revive item, the units at 0 HP: the
 *        targets come back above 0 and are alive (BattlePlayer@IsAlive).
 *        Prints the item's type and which branch it takes. Fails before when
 *        it is of type 0.
 *   SB8  Control, a skill's way: ActionResult@0 on the unit, Hp::set, Apply:
 *        the HP rises. Passes before too.
 *   SB9  Control, the map's way: LocalGame@UseItem with the HP item on the
 *        Player: the HP rises. Passes before too.
 *   SB10 The HP item used 50 times by the same unit, each action released
 *        after its use: every use heals, and the units' counts and the
 *        number of BattlePlayer pages that hold a Player (the units and any
 *        copy of one) are what they were after the first use. The live slot
 *        count and the Player pages grow by the same amount before the change
 *        and after it (one Player page and 20 live slots per use, measured
 *        before the change): they are checked not to grow by more than that
 *        over the 49 uses after the first. That growth was measured with the
 *        engine image XS4_SHARE_IMAGE named for those runs; with another
 *        image it has to be measured again. Fails before (no use heals).
 * Save files and images go to a mkdtemp folder (save_persist's
 * sp_setup_dir), removed at the end of each case. Requires
 * struct_assign_string_fixture.inc (its helpers), resume_image_fixture.inc,
 * save_persist_fixture.inc, base_ui_fixture.inc (probe_mainex_set) and
 * first_overload_fixture.inc (the HLL lookup).
 */

/* --- lookups -------------------------------------------------------------- */

/* sas_desc with 16 buffers in turn (a printf line here takes up to 8). */
static const char *wsa_desc(int slot)
{
	static char buf[16][160];
	static int k;
	char *b = buf[k++ & 15];
	snprintf(b, 160, "%s", sas_desc(slot));
	return b;
}

static int wsa_member(int sno, const char *name)
{
	struct ain_struct *as = &ain->structures[sno];
	int m = -1, n = 0;
	for (int i = 0; i < as->nr_members; i++)
		if (as->members[i].name && !strcmp(as->members[i].name, name)) {
			m = i;
			n++;
		}
	if (n != 1)
		xc_env_fail("a member the case needs is not in its struct exactly once");
	return m;
}

/* A function by name and argument count whose argument argi has the type
 * data (and the struct struc when struc >= 0). */
static int wsa_fn_arg(const char *name, int nargs, int argi, enum ain_data_type data, int struc)
{
	for (int i = 0; i < ain->nr_functions; i++) {
		struct ain_function *f = &ain->functions[i];
		if (strcmp(f->name, name) || f->nr_args != nargs)
			continue;
		if (argi >= 0 && (f->vars[argi].type.data != data || (struc >= 0 && f->vars[argi].type.struc != struc)))
			continue;
		return i;
	}
	xc_env_fail("a function the case needs is not in this AIN");
	return -1;
}

static int wsa_fn(const char *name, int nargs) { return wsa_fn_arg(name, nargs, -1, AIN_VOID, -1); }

/* Live pages of struct sno. */
static int wsa_pages(int sno)
{
	int n = 0;
	for (size_t i = 2; i < heap_size; i++)
		if (HEAP_REF(i) > 0 && heap[i].type == VM_PAGE && heap[i].page && heap[i].page->type == STRUCT_PAGE
		    && heap[i].page->index == sno)
			n++;
	return n;
}

static bool wsa_is_obj(int slot, int sno)
{
	return slot > 0 && page_index_valid(slot) && heap[slot].page && heap[slot].page->type == STRUCT_PAGE
		&& heap[slot].page->index == sno;
}

/* Live BattlePlayer pages whose m_player holds a live page (the units and
 * any copy of one; not the empty objects this VM allocates for wrap<struct>
 * members). */
static int wsa_unit_pages(void)
{
	int bps = sas_struct("BattlePlayer");
	int m = wsa_member(bps, "m_player");
	int n = 0;
	for (size_t i = 2; i < heap_size; i++)
		if (wsa_is_obj((int)i, bps) && heap[i].page->nr_vars > m && page_index_valid(heap[i].page->values[m].i))
			n++;
	return n;
}

/* --- arrays --------------------------------------------------------------- */

/* Replaces the (empty) array page that member m of obj has with a new one of
 * the same kind holding the n values (the values' references go to the
 * array). Returns the array's slot. */
static int wsa_fill_member_array(int obj, int m, const int *vals, int n)
{
	int old = sas_v(obj)[m].i;
	XC_CHECK(page_index_valid(old) && heap[old].page && heap[old].page->type == ARRAY_PAGE,
		 "the member %d has no array page (%s)", m, wsa_desc(old));
	struct page *op = page_index_valid(old) ? heap[old].page : NULL;
	struct page *p = alloc_page(ARRAY_PAGE, op ? op->a_type : AIN_ARRAY, n);
	if (op)
		p->array = op->array;
	p->array.rank = 1;
	for (int i = 0; i < n; i++)
		p->values[i].i = vals[i];
	int a = heap_alloc_page(p);
	sas_v(obj)[m].i = a;
	if (old > 0)
		heap_unref(old);
	return a;
}

static struct page *wsa_array(int slot)
{
	return page_index_valid(slot) && heap[slot].page && heap[slot].page->type == ARRAY_PAGE ? heap[slot].page : NULL;
}

/* --- member finders ------------------------------------------------------- */
typedef bool (*wsa_pred)(const struct ain_type *t, int sno);

/* The struct with the fewest members, no destructor, that has a member the
 * predicate takes. */
static bool wsa_find(wsa_pred pred, int *sno, int *mno)
{
	int best = -1, bm = -1;
	for (int s = 0; s < ain->nr_structures; s++) {
		struct ain_struct *as = &ain->structures[s];
		if (as->destructor > 0)
			continue;
		for (int m = 0; m < as->nr_members; m++) {
			if (!pred(&as->members[m].type, s))
				continue;
			if (best < 0 || as->nr_members < ain->structures[best].nr_members) {
				best = s;
				bm = m;
			}
			break;
		}
	}
	*sno = best;
	*mno = bm;
	return best >= 0;
}

static const struct ain_type *wsa_in(const struct ain_type *t) { return t ? t->array_type : NULL; }
static bool wsa_p_iface(const struct ain_type *t, int s) { (void)s; return t->data == AIN_IFACE; }
static bool wsa_p_opt_wrap_struct(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_OPTION && wsa_in(t) && wsa_in(t)->data == AIN_WRAP && wsa_in(wsa_in(t))
		&& wsa_in(wsa_in(t))->data == AIN_STRUCT;
}
static bool wsa_p_opt_struct(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_OPTION && wsa_in(t) && wsa_in(t)->data == AIN_STRUCT && sas_plain_struct_no(wsa_in(t)->struc);
}
static bool wsa_p_nested_array(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_ARRAY && wsa_in(t) && wsa_in(t)->data == AIN_ARRAY;
}
static bool wsa_p_delegate(const struct ain_type *t, int s) { (void)s; return t->data == AIN_DELEGATE; }
static bool wsa_p_struct_array(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_ARRAY && wsa_in(t) && wsa_in(t)->data == AIN_STRUCT && sas_plain_struct_no(wsa_in(t)->struc);
}
static bool wsa_p_string_array(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_ARRAY && wsa_in(t) && wsa_in(t)->data == AIN_STRING;
}
/* A member that holds another object of its own struct: wrap<X>,
 * option<wrap<X>> or array<wrap<X>>. */
static bool wsa_p_self(const struct ain_type *t, int s)
{
	const struct ain_type *w = t;
	if (w->data == AIN_OPTION || (w->data == AIN_ARRAY && w->rank <= 1))
		w = wsa_in(w);
	return w && w->data == AIN_WRAP && wsa_in(w) && wsa_in(w)->data == AIN_STRUCT && w->struc == s;
}

/* --- the ActionResult cases ----------------------------------------------- */
struct wsa_ar {
	int ar, bp, target, buff;
};

static struct wsa_ar wsa_ar_types(void)
{
	struct wsa_ar t;
	t.ar = sas_struct("ActionResult");
	t.bp = sas_struct("BattlePlayer");
	t.target = wsa_member(t.ar, "m_target");
	t.buff = wsa_member(t.ar, "<Buff>");
	const struct ain_type *mt = &ain->structures[t.ar].members[t.target].type;
	if (mt->data != AIN_WRAP || mt->struc != t.bp || ain->structures[t.ar].destructor > 0
	    || ain->structures[t.bp].destructor > 0)
		xc_env_fail("ActionResult is not the struct this case was written for");
	return t;
}

/* A new ActionResult whose m_target is obj (retained once; -1 for none). */
static int wsa_new_ar(struct wsa_ar *t, int obj)
{
	int a = alloc_struct(t->ar);
	int old = sas_v(a)[t->target].i;
	if (old > 0)
		heap_unref(old);
	if (obj > 0)
		heap_ref(obj);
	sas_v(a)[t->target].i = obj;
	return a;
}

static void wsa_sh1(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int p = alloc_struct(t.bp), q = alloc_struct(t.bp);
	int a = wsa_new_ar(&t, q), b = wsa_new_ar(&t, p);
	int pages0 = wsa_pages(t.bp), pr = HEAP_REF(p), qr = HEAP_REF(q);
	heap_struct_assign(a, b);
	int r = sas_v(a)[t.target].i;
	printf("  SH1 m_target %s (P %s, Q %s); BattlePlayer pages %d -> %d\n", wsa_desc(r), wsa_desc(p), wsa_desc(q), pages0,
	       wsa_pages(t.bp));
	XC_CHECK(r == p, "SH1 the destination's m_target is %s, want P (%d) itself", wsa_desc(r), p);
	XC_CHECK(HEAP_REF(p) == pr + 1 && HEAP_REF(q) == qr - 1, "SH1 P ref %d (was %d, want +1), Q ref %d (was %d, want -1)",
		 HEAP_REF(p), pr, HEAP_REF(q), qr);
	XC_CHECK(wsa_pages(t.bp) == pages0, "SH1 %d BattlePlayer page(s) made", wsa_pages(t.bp) - pages0);
	heap_unref(a);
	XC_CHECK(HEAP_REF(p) == pr && HEAP_REF(q) == qr - 1, "SH1 after A went: P ref %d (want %d), Q ref %d (want %d)",
		 HEAP_REF(p), pr, HEAP_REF(q), qr - 1);
}

static void wsa_sh2(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int p = alloc_struct(t.bp);
	int a = wsa_new_ar(&t, p), b = wsa_new_ar(&t, p);
	int pr = HEAP_REF(p), pages0 = wsa_pages(t.bp);
	heap_struct_assign(a, b);
	int r = sas_v(a)[t.target].i;
	printf("  SH2 both hold P: m_target %s (P %s)\n", wsa_desc(r), wsa_desc(p));
	XC_CHECK(r == p && HEAP_REF(p) == pr, "SH2 m_target %s, P ref %d (was %d), want P with its count unchanged",
		 wsa_desc(r), HEAP_REF(p), pr);
	XC_CHECK(wsa_pages(t.bp) == pages0, "SH2 %d BattlePlayer page(s) made", wsa_pages(t.bp) - pages0);
}

static void wsa_sh3(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int p = alloc_struct(t.bp);
	int a = wsa_new_ar(&t, -1), b = wsa_new_ar(&t, p);
	int pr = HEAP_REF(p);
	heap_struct_assign(a, b);
	int r = sas_v(a)[t.target].i;
	printf("  SH3 over -1: m_target %s (P %s)\n", wsa_desc(r), wsa_desc(p));
	XC_CHECK(r == p && HEAP_REF(p) == pr + 1, "SH3 m_target %s, P ref %d (was %d), want P retained once", wsa_desc(r),
		 HEAP_REF(p), pr);
}

static void wsa_sh4(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int q = alloc_struct(t.bp);
	int a = wsa_new_ar(&t, q), b = wsa_new_ar(&t, -1);
	int qr = HEAP_REF(q);
	size_t live0 = live_slots();
	heap_struct_assign(a, b);
	int r = sas_v(a)[t.target].i;
	printf("  SH4 from -1: m_target %s (Q %s)\n", wsa_desc(r), wsa_desc(q));
	XC_CHECK(r == -1 && HEAP_REF(q) == qr - 1, "SH4 m_target %s, Q ref %d (was %d), want -1 and Q released once",
		 wsa_desc(r), HEAP_REF(q), qr);
	XC_CHECK(live_slots() == live0, "SH4 %zd slot(s) made", (ssize_t)(live_slots() - live0));
}

static void wsa_sh5(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	/* a handle that is not live */
	int a = wsa_new_ar(&t, -1), b = wsa_new_ar(&t, -1);
	int n = sas_dead_handle();
	sas_v(b)[t.target].i = n;
	size_t live1 = live_slots();
	heap_struct_assign(a, b);
	int r = sas_v(a)[t.target].i;
	printf("  SH5 not live: %s -> %s\n", wsa_desc(n), wsa_desc(r));
	XC_CHECK(r == n && !heap_index_valid(n) && HEAP_REF(n) == 0 && live_slots() == live1,
		 "SH5 not live: the member is %s (want %d moved), the slot %s, %zd slot(s) made", wsa_desc(r), n, wsa_desc(n),
		 (ssize_t)(live_slots() - live1));
	sas_v(a)[t.target].i = -1;
	sas_v(b)[t.target].i = -1;
	/* the first handle beyond the heap when the assignment starts */
	live1 = live_slots();
	int far = (int)heap_size;
	sas_v(b)[t.target].i = far;
	heap_struct_assign(a, b);
	r = sas_v(a)[t.target].i;
	printf("  SH5 beyond the heap (heap size %d when it began): %d -> %s\n", far, far, wsa_desc(r));
	XC_CHECK(r == far && live_slots() == live1, "SH5 beyond the heap: the member is %s (want %d), %zd slot(s) made",
		 wsa_desc(r), far, (ssize_t)(live_slots() - live1));
	sas_v(a)[t.target].i = -1;
	sas_v(b)[t.target].i = -1;
	/* a live string slot */
	int s = sas_str(SAS_TEXT);
	sas_v(b)[t.target].i = s;
	heap_struct_assign(a, b);
	r = sas_v(a)[t.target].i;
	printf("  SH5 a string: %s -> %s\n", wsa_desc(s), wsa_desc(r));
	XC_CHECK(r != s && sas_is_str(r, SAS_TEXT) && HEAP_REF(s) == 1, "SH5 a string: the member is %s (source %s), want a new "
		 "string with the text", wsa_desc(r), wsa_desc(s));
	/* a live page slot without a page */
	int x = sas_pageless_slot(1);
	sas_v(b)[t.target].i = x;
	int pl0 = sas_pageless();
	heap_struct_assign(a, b);
	r = sas_v(a)[t.target].i;
	printf("  SH5 a page slot without a page: %s -> %s\n", wsa_desc(x), wsa_desc(r));
	XC_CHECK(r == x && HEAP_REF(x) == 2 && sas_pageless() == pl0, "SH5 without a page: the member is %s (source %s), %d "
		 "page slot(s) without a page more, want the same slot retained once", wsa_desc(r), wsa_desc(x), sas_pageless() - pl0);
}

/* --- SH6 interface, SH7 wrap of an interface wrap ------------------------- */
static void wsa_sh6(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_iface, &sno, &m))
		xc_env_fail("no struct with an interface member");
	if (m + 1 >= ain->structures[sno].nr_members || ain->structures[sno].members[m + 1].type.data != AIN_VOID)
		xc_env_fail("the interface member has no second slot");
	int inner = ri_plain_struct();
	xc_ready();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int obj = alloc_struct(inner), old = alloc_struct(inner);
	sas_v(src)[m].i = obj;
	sas_v(src)[m + 1].i = 3;
	heap_ref(old);
	sas_v(dst)[m].i = old;
	sas_v(dst)[m + 1].i = 5;
	int oref = HEAP_REF(obj), dref = HEAP_REF(old);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SH6 %s.%s: %s -> %s, offset %d; old %s\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
	       wsa_desc(obj), wsa_desc(r), sas_v(dst)[m + 1].i, wsa_desc(old));
	XC_CHECK(r == obj && HEAP_REF(obj) == oref + 1, "SH6 the member is %s, want the object retained once (ref %d)",
		 wsa_desc(r), oref + 1);
	XC_CHECK(sas_v(dst)[m + 1].i == 3, "SH6 the second slot is %d, want 3", sas_v(dst)[m + 1].i);
	XC_CHECK(HEAP_REF(old) == dref - 1, "SH6 the old object's count %d, want %d", HEAP_REF(old), dref - 1);
	heap_unref(dst);
	XC_CHECK(HEAP_REF(obj) == oref, "SH6 after the destination went the object's count is %d, want %d", HEAP_REF(obj),
		 oref);
}

static void wsa_sh7(void)
{
	int bps = sas_struct("BattlePlayer");
	int m = wsa_member(bps, "m_player");
	const struct ain_type *t = &ain->structures[bps].members[m].type;
	if (t->data != AIN_WRAP || !wsa_in(t) || wsa_in(t)->data != AIN_IFACE_WRAP || m + 1 >= ain->structures[bps].nr_members
	    || ain->structures[bps].members[m + 1].type.data != AIN_VOID || ain->structures[bps].destructor > 0)
		xc_env_fail("BattlePlayer.m_player is not the wrap of an interface wrap this case was written for");
	int inner = ri_plain_struct();
	xc_ready();
	int src = alloc_struct(bps), dst = alloc_struct(bps);
	int obj = alloc_struct(inner), other = alloc_struct(inner);
	sas_v(src)[m].i = obj;
	sas_v(src)[m + 1].i = other; /* a live slot number as the offset */
	int oref = HEAP_REF(obj), xref = HEAP_REF(other);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i, r2 = sas_v(dst)[m + 1].i;
	printf("  SH7 m_player: %s -> %s, second slot %d (other %s)\n", wsa_desc(obj), wsa_desc(r), r2, wsa_desc(other));
	XC_CHECK(r == obj && HEAP_REF(obj) == oref + 1, "SH7 the member is %s, want the object retained once", wsa_desc(r));
	XC_CHECK(r2 == other && HEAP_REF(other) == xref, "SH7 the second slot is %d (other ref %d, was %d), want moved and "
		 "not retained", r2, HEAP_REF(other), xref);
	heap_unref(dst);
	XC_CHECK(HEAP_REF(obj) == oref && HEAP_REF(other) == xref, "SH7 after the destination went: object ref %d (want %d), "
		 "other ref %d (want %d)", HEAP_REF(obj), oref, HEAP_REF(other), xref);
}

/* --- SH8 option<wrap<struct>> --------------------------------------------- */
static void wsa_sh8(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_opt_wrap_struct, &sno, &m))
		xc_env_fail("no struct with an option<wrap<struct>> member");
	if (ss_type_slot_count(&ain->structures[sno].members[m].type) != 2)
		xc_env_fail("the option member does not take two slots");
	int inner = ri_plain_struct();
	xc_ready();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	printf("  SH8 %s.%s: new objects (%d, %d) (%d, %d)\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
	       sas_v(src)[m].i, sas_v(src)[m + 1].i, sas_v(dst)[m].i, sas_v(dst)[m + 1].i);
	/* the case keeps one reference of each object; src holds its own */
	int obj = alloc_struct(inner), obj2 = alloc_struct(inner);
	/* a value over none */
	heap_ref(obj);
	sas_v(src)[m].i = obj;
	sas_v(src)[m + 1].i = 0;
	int oref = HEAP_REF(obj);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SH8 a value over none: (%s, %d)\n", wsa_desc(r), sas_v(dst)[m + 1].i);
	XC_CHECK(r == obj && sas_v(dst)[m + 1].i == 0 && HEAP_REF(obj) == oref + 1,
		 "SH8 a value over none: (%s, %d), want the object retained once, flag 0", wsa_desc(r), sas_v(dst)[m + 1].i);
	/* a value over another value */
	heap_unref(obj); /* src's reference */
	heap_ref(obj2);
	sas_v(src)[m].i = obj2;
	int o2ref = HEAP_REF(obj2);
	int before = sas_v(dst)[m].i;
	int bref = before > 0 && (size_t)before < heap_size ? HEAP_REF(before) : 0;
	heap_struct_assign(dst, src);
	r = sas_v(dst)[m].i;
	printf("  SH8 a value over a value: (%s, %d), old %s\n", wsa_desc(r), sas_v(dst)[m + 1].i, wsa_desc(before));
	XC_CHECK(r == obj2 && sas_v(dst)[m + 1].i == 0 && HEAP_REF(obj2) == o2ref + 1,
		 "SH8 a value over a value: (%s, %d), want the new object retained once", wsa_desc(r), sas_v(dst)[m + 1].i);
	XC_CHECK(before != obj || HEAP_REF(obj) == bref - 1, "SH8 the old object's count %d, want %d", HEAP_REF(obj),
		 bref - 1);
	/* none over a value */
	heap_unref(obj2); /* src's reference */
	sas_v(src)[m].i = -1;
	sas_v(src)[m + 1].i = 1;
	before = sas_v(dst)[m].i;
	bref = before > 0 && (size_t)before < heap_size ? HEAP_REF(before) : 0;
	heap_struct_assign(dst, src);
	printf("  SH8 none over a value: (%d, %d), old %s\n", sas_v(dst)[m].i, sas_v(dst)[m + 1].i, wsa_desc(before));
	XC_CHECK(sas_v(dst)[m].i == -1 && sas_v(dst)[m + 1].i == 1, "SH8 none over a value: (%d, %d), want (-1, 1)",
		 sas_v(dst)[m].i, sas_v(dst)[m + 1].i);
	XC_CHECK(before != obj2 || HEAP_REF(obj2) == bref - 1, "SH8 none over a value: the old payload %s, want released once",
		 wsa_desc(before));
}

/* --- SH9, SH10 arrays of wraps -------------------------------------------- */
static void wsa_sh9(void)
{
	int br = sas_struct("BuffResult"), be = sas_struct("BuffEffect");
	int m = wsa_member(br, "m_buffs");
	const struct ain_type *t = &ain->structures[br].members[m].type;
	if (t->data != AIN_ARRAY || !wsa_in(t) || wsa_in(t)->data != AIN_WRAP || ain->structures[br].destructor > 0)
		xc_env_fail("BuffResult.m_buffs is not the array of wraps this case was written for");
	xc_ready();
	int src = alloc_struct(br), dst = alloc_struct(br);
	int e1 = alloc_struct(be), e2 = alloc_struct(be), e0 = alloc_struct(be);
	int sa = wsa_fill_member_array(src, m, (int[]){ e1, e2 }, 2);
	heap_ref(e0); /* a second holder */
	int da = wsa_fill_member_array(dst, m, (int[]){ e0 }, 1);
	struct page *dap = wsa_array(da);
	heap_ref(da); /* the case's own reference: the slot stays the old array */
	int r1 = HEAP_REF(e1), r2 = HEAP_REF(e2), r0 = HEAP_REF(e0), dr = HEAP_REF(da);
	heap_struct_assign(dst, src);
	int a = sas_v(dst)[m].i;
	struct page *p = wsa_array(a);
	printf("  SH9 m_buffs %s (source %s, old %s): %s, %s; old element %s\n", wsa_desc(a), wsa_desc(sa), wsa_desc(da),
	       p && p->nr_vars > 0 ? wsa_desc(p->values[0].i) : "-", p && p->nr_vars > 1 ? wsa_desc(p->values[1].i) : "-",
	       wsa_desc(e0));
	XC_CHECK(p && a != sa && p->nr_vars == 2, "SH9 the destination's array is %s, want a new array page of two", wsa_desc(a));
	if (p && p->nr_vars == 2)
		XC_CHECK(p->values[0].i == e1 && p->values[1].i == e2 && HEAP_REF(e1) == r1 + 1 && HEAP_REF(e2) == r2 + 1,
			 "SH9 the elements are %s, %s, want the source's objects retained once more", wsa_desc(p->values[0].i),
			 wsa_desc(p->values[1].i));
	XC_CHECK(HEAP_REF(da) == dr - 1 && wsa_array(da) == dap && HEAP_REF(e0) == r0,
		 "SH9 the old array %s (ref was %d), old element %s (ref was %d), want the array released once and still the "
		 "same page while the case holds it", wsa_desc(da), dr, wsa_desc(e0), r0);
	heap_unref(da);
	XC_CHECK(!heap_index_valid(da) && HEAP_REF(e0) == r0 - 1, "SH9 after the case let the old array go: %s, old element "
		 "%s, want both released once", wsa_desc(da), wsa_desc(e0));
	heap_unref(dst);
	XC_CHECK(HEAP_REF(e1) == r1 && HEAP_REF(e2) == r2, "SH9 after the destination went: %s, %s", wsa_desc(e1), wsa_desc(e2));
}

static void wsa_sh10(void)
{
	struct wsa_ar t = wsa_ar_types();
	int br = sas_struct("BuffResult"), be = sas_struct("BuffEffect");
	int mb = wsa_member(br, "m_buffs");
	if (ain->structures[t.ar].members[t.buff].type.data != AIN_STRUCT || ain->structures[t.ar].members[t.buff].type.struc != br)
		xc_env_fail("ActionResult.<Buff> is not a BuffResult value");
	xc_ready();
	int a = wsa_new_ar(&t, -1), b = wsa_new_ar(&t, -1);
	int sb = alloc_struct(br), db = alloc_struct(br);
	int e1 = alloc_struct(be);
	wsa_fill_member_array(sb, mb, (int[]){ e1 }, 1);
	sas_v(b)[t.buff].i = sb;
	sas_v(a)[t.buff].i = db;
	int r1 = HEAP_REF(e1);
	heap_struct_assign(a, b);
	int nb = sas_v(a)[t.buff].i;
	struct page *p = wsa_is_obj(nb, br) ? wsa_array(sas_v(nb)[mb].i) : NULL;
	printf("  SH10 <Buff> %s (source %s): m_buffs[0] %s\n", wsa_desc(nb), wsa_desc(sb),
	       p && p->nr_vars > 0 ? wsa_desc(p->values[0].i) : "-");
	XC_CHECK(wsa_is_obj(nb, br) && nb != sb, "SH10 <Buff> is %s, want a new BuffResult (nested values are copied)",
		 wsa_desc(nb));
	XC_CHECK(p && p->nr_vars == 1 && p->values[0].i == e1 && HEAP_REF(e1) == r1 + 1,
		 "SH10 its m_buffs does not hold the source's object retained once more");
}

/* --- SH11 what stays a copy ----------------------------------------------- */
static void wsa_sh11(void)
{
	int sno, m;
	xc_ready();
	/* an option<struct> payload */
	if (wsa_find(wsa_p_opt_struct, &sno, &m)) {
		int in = ain->structures[sno].members[m].type.array_type->struc;
		int src = alloc_struct(sno), dst = alloc_struct(sno), obj = alloc_struct(in);
		sas_v(src)[m].i = obj;
		sas_v(src)[m + 1].i = 0;
		int oref = HEAP_REF(obj);
		heap_struct_assign(dst, src);
		int r = sas_v(dst)[m].i;
		printf("  SH11 option<struct> %s.%s: %s -> %s\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
		       wsa_desc(obj), wsa_desc(r));
		XC_CHECK(r != obj && wsa_is_obj(r, in) && HEAP_REF(obj) == oref, "SH11 option<struct>: %s, want a new object",
			 wsa_desc(r));
	} else {
		XC_CHECK(false, "SH11 no struct with an option<struct> member");
	}
	/* array<array<...>> */
	if (wsa_find(wsa_p_nested_array, &sno, &m)) {
		int src = alloc_struct(sno), dst = alloc_struct(sno);
		struct page *ip = alloc_page(ARRAY_PAGE, AIN_ARRAY_FLOAT, 2);
		ip->array.rank = 1;
		ip->array.struct_type = -1;
		ip->values[0].f = 1.5f;
		ip->values[1].f = 2.5f;
		int in = heap_alloc_page(ip);
		int oa = wsa_fill_member_array(src, m, (int[]){ in }, 1);
		heap_struct_assign(dst, src);
		struct page *p = wsa_array(sas_v(dst)[m].i);
		int e = p && p->nr_vars == 1 ? p->values[0].i : -9;
		struct page *ep = wsa_array(e);
		printf("  SH11 array<array> %s.%s: %s [%s] -> %s [%s]\n", ain->structures[sno].name,
		       ain->structures[sno].members[m].name, wsa_desc(oa), wsa_desc(in), wsa_desc(sas_v(dst)[m].i), wsa_desc(e));
		XC_CHECK(p && sas_v(dst)[m].i != oa && e != in && ep && ep->nr_vars == 2 && ep->values[0].f == 1.5f
			 && HEAP_REF(in) == 1, "SH11 array<array>: want a new outer array holding a new inner array, the source's "
			 "inner array not retained");
	} else {
		XC_CHECK(false, "SH11 no struct with an array<array> member");
	}
	/* a delegate member */
	if (wsa_find(wsa_p_delegate, &sno, &m)) {
		int src = alloc_struct(sno), dst = alloc_struct(sno);
		int d = heap_alloc_page(alloc_page(DELEGATE_PAGE, 0, 0));
		if (sas_v(src)[m].i > 0)
			heap_unref(sas_v(src)[m].i);
		sas_v(src)[m].i = d;
		heap_struct_assign(dst, src);
		int r = sas_v(dst)[m].i;
		printf("  SH11 delegate %s.%s: %s -> %s\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
		       wsa_desc(d), wsa_desc(r));
		XC_CHECK(r != d && page_index_valid(r) && heap[r].page && heap[r].page->type == DELEGATE_PAGE && HEAP_REF(d) == 1,
			 "SH11 delegate: %s, want a new delegate page", wsa_desc(r));
	} else {
		XC_CHECK(false, "SH11 no struct with a delegate member");
	}
	/* an array of struct values */
	if (wsa_find(wsa_p_struct_array, &sno, &m)) {
		int in = ain->structures[sno].members[m].type.array_type->struc;
		int src = alloc_struct(sno), dst = alloc_struct(sno), obj = alloc_struct(in);
		int oa = wsa_fill_member_array(src, m, (int[]){ obj }, 1);
		heap_struct_assign(dst, src);
		struct page *p = wsa_array(sas_v(dst)[m].i);
		int e = p && p->nr_vars == 1 ? p->values[0].i : -9;
		printf("  SH11 array<struct> %s.%s: %s [%s] -> %s [%s]\n", ain->structures[sno].name,
		       ain->structures[sno].members[m].name, wsa_desc(oa), wsa_desc(obj), wsa_desc(sas_v(dst)[m].i), wsa_desc(e));
		XC_CHECK(p && sas_v(dst)[m].i != oa && e != obj && wsa_is_obj(e, in) && HEAP_REF(obj) == 1,
			 "SH11 array<struct>: want a new array holding a new object");
	} else {
		XC_CHECK(false, "SH11 no struct with an array<struct> member");
	}
	/* an array of strings */
	if (wsa_find(wsa_p_string_array, &sno, &m)) {
		int src = alloc_struct(sno), dst = alloc_struct(sno), s = sas_str(SAS_TEXT);
		int oa = wsa_fill_member_array(src, m, (int[]){ s }, 1);
		heap_struct_assign(dst, src);
		struct page *p = wsa_array(sas_v(dst)[m].i);
		int e = p && p->nr_vars == 1 ? p->values[0].i : -9;
		printf("  SH11 array<string> %s.%s: %s [%s] -> %s [%s]\n", ain->structures[sno].name,
		       ain->structures[sno].members[m].name, wsa_desc(oa), wsa_desc(s), wsa_desc(sas_v(dst)[m].i), wsa_desc(e));
		XC_CHECK(p && sas_v(dst)[m].i != oa && e != s && sas_is_str(e, SAS_TEXT) && HEAP_REF(s) == 1,
			 "SH11 array<string>: want a new array holding a new string");
	} else {
		XC_CHECK(false, "SH11 no struct with an array<string> member");
	}
}

/* --- SH12 the source only through the destination ------------------------- */

/* tt holds u, s holds tt through member m; each held only there. */
static void wsa_self_chain(int sno, int m, int s, int tt, int u)
{
	const struct ain_type *t = &ain->structures[sno].members[m].type;
	if (t->data == AIN_ARRAY) {
		wsa_fill_member_array(tt, m, (int[]){ u }, 1);
		wsa_fill_member_array(s, m, (int[]){ tt }, 1);
		return;
	}
	if (sas_v(tt)[m].i > 0)
		heap_unref(sas_v(tt)[m].i);
	if (sas_v(s)[m].i > 0)
		heap_unref(sas_v(s)[m].i);
	sas_v(tt)[m].i = u;
	sas_v(s)[m].i = tt;
	if (t->data == AIN_OPTION) {
		sas_v(tt)[m + 1].i = 0;
		sas_v(s)[m + 1].i = 0;
	}
}

static void wsa_sh12(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_self, &sno, &m))
		xc_env_fail("no struct with a member that holds an object of its own struct");
	const struct ain_type *t = &ain->structures[sno].members[m].type;
	xc_ready();
	int s = alloc_struct(sno), tt = alloc_struct(sno), u = alloc_struct(sno);
	wsa_self_chain(sno, m, s, tt, u);
	printf("  SH12 %s.%s: S %s holds T %s, which holds U %s\n", ain->structures[sno].name,
	       ain->structures[sno].members[m].name, wsa_desc(s), wsa_desc(tt), wsa_desc(u));
	heap_struct_assign(s, tt);
	bool ok = wsa_is_obj(s, sno) && heap[s].page->nr_vars == ain->structures[sno].nr_members;
	XC_CHECK(ok, "SH12 the destination is %s after the assignment, want an object of its struct", wsa_desc(s));
	if (!ok)
		return;
	int r = sas_v(s)[m].i;
	if (t->data == AIN_ARRAY) {
		struct page *p = wsa_array(r);
		r = p && p->nr_vars == 1 ? p->values[0].i : -9;
	}
	printf("  SH12 S holds %s; T %s\n", wsa_desc(r), wsa_desc(tt));
	XC_CHECK(r == u && wsa_is_obj(u, sno) && HEAP_REF(u) == 1, "SH12 S holds %s, want U with one reference", wsa_desc(r));
	heap_unref(s);
	XC_CHECK(!heap_index_valid(u), "SH12 U is still live after S went");
}

/* --- SH13 version guard --------------------------------------------------- */
static void wsa_sh13(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int p = alloc_struct(t.bp);
	int a = wsa_new_ar(&t, -1), b = wsa_new_ar(&t, p);
	int pr = HEAP_REF(p);
	int saved = ain->version;
	ain->version = 13;
	heap_struct_assign(a, b);
	ain->version = saved;
	int r = sas_v(a)[t.target].i;
	printf("  SH13 version 13: m_target %s (P %s)\n", wsa_desc(r), wsa_desc(p));
	XC_CHECK(r != p && wsa_is_obj(r, t.bp) && HEAP_REF(p) == pr, "SH13 version 13: m_target %s, want a new BattlePlayer "
		 "page as before the change", wsa_desc(r));
	/* the order below v14: SH12's assignment as before the change */
	int sno, m;
	if (!wsa_find(wsa_p_self, &sno, &m))
		xc_env_fail("no struct with a member that holds an object of its own struct");
	int s = alloc_struct(sno), tt = alloc_struct(sno), u = alloc_struct(sno);
	wsa_self_chain(sno, m, s, tt, u);
	ain->version = 13;
	heap_struct_assign(s, tt);
	ain->version = saved;
	printf("  SH13 version 13, the source only through the destination: S %s\n", wsa_desc(s));
	XC_CHECK(page_index_valid(s) && !heap[s].page, "SH13 version 13: the destination is %s, want no page (the old page "
		 "released before the copy, as before the change)", wsa_desc(s));
}

/* --- SH14 long run -------------------------------------------------------- */
static void wsa_sh14(void)
{
	struct wsa_ar t = wsa_ar_types();
	xc_ready();
	int p = alloc_struct(t.bp), q = alloc_struct(t.bp);
	int s1 = wsa_new_ar(&t, p), s2 = wsa_new_ar(&t, q), d = wsa_new_ar(&t, -1);
	int pr = HEAP_REF(p), qr = HEAP_REF(q), pages0 = wsa_pages(t.bp);
	size_t live2 = 0;
	for (int i = 0; i < 500; i++) {
		heap_struct_assign(d, i % 2 ? s2 : s1);
		if (i == 1)
			live2 = live_slots();
	}
	int r = sas_v(d)[t.target].i;
	printf("  SH14 after 500: live %zu (after two %zu), m_target %s, P %s, Q %s, BattlePlayer pages %d (was %d)\n",
	       live_slots(), live2, wsa_desc(r), wsa_desc(p), wsa_desc(q), wsa_pages(t.bp), pages0);
	XC_CHECK(live_slots() == live2, "SH14 the live slots grew: %zu, %zu after two", live_slots(), live2);
	XC_CHECK(r == q && HEAP_REF(q) == qr + 1 && HEAP_REF(p) == pr, "SH14 m_target %s, P ref %d (was %d), Q ref %d (was %d), "
		 "want Q retained once", wsa_desc(r), HEAP_REF(p), pr, HEAP_REF(q), qr);
	XC_CHECK(wsa_pages(t.bp) == pages0, "SH14 %d BattlePlayer page(s) more", wsa_pages(t.bp) - pages0);
	heap_unref(d);
	heap_unref(s1);
	heap_unref(s2);
	XC_CHECK(HEAP_REF(p) == 1 && HEAP_REF(q) == 1, "SH14 after all went: P ref %d, Q ref %d, want 1", HEAP_REF(p),
		 HEAP_REF(q));
}

/* --- SH15 Array.Fill, the older path -------------------------------------- */
static void wsa_sh15(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_opt_wrap_struct, &sno, &m))
		xc_env_fail("no struct with an option<wrap<struct>> member");
	int lib = fo_find_lib("Array");
	int fill = fo_find_fn(lib, "Fill", 2, 0, 0);
	int inner = ri_plain_struct();
	xc_ready();
	int e[2] = { alloc_struct(sno), alloc_struct(sno) };
	struct page *ap = alloc_page(ARRAY_PAGE, AIN_ARRAY_STRUCT, 2);
	ap->array.rank = 1;
	ap->array.struct_type = sno;
	ap->values[0].i = e[0];
	ap->values[1].i = e[1];
	int arr = heap_alloc_page(ap);
	int v = alloc_struct(sno), obj = alloc_struct(inner);
	sas_v(v)[m].i = obj;
	sas_v(v)[m + 1].i = 0;
	int oref = HEAP_REF(obj);
	heap_ref(v); /* the reference the call gives back */
	int sp = stack_ptr;
	stack_push(arr);
	stack_push(v);
	hll_call(lib, fill, 2);
	stack_ptr = sp;
	struct page *p = wsa_array(arr);
	int x0 = p && p->nr_vars == 2 && wsa_is_obj(p->values[0].i, sno) ? sas_v(p->values[0].i)[m].i : -9;
	int x1 = p && p->nr_vars == 2 && wsa_is_obj(p->values[1].i, sno) ? sas_v(p->values[1].i)[m].i : -9;
	printf("  SH15 Fill of %s values (%s): payloads %s, %s (object %s)\n", ain->structures[sno].name,
	       ain->structures[sno].members[m].name, wsa_desc(x0), wsa_desc(x1), wsa_desc(obj));
	XC_CHECK(x0 == obj && x1 == obj && HEAP_REF(obj) == oref + 2, "SH15 the elements' payloads are %s, %s, want the value's "
		 "object retained once per element", wsa_desc(x0), wsa_desc(x1));
	XC_CHECK(p && p->values[0].i != v && p->values[1].i != v, "SH15 an element is the value itself");
}

/* --- SH16 arrays of options and of interfaces ----------------------------- */
static bool wsa_p_opt_wrap_array(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_ARRAY && t->rank <= 1 && wsa_in(t) && wsa_p_opt_wrap_struct(wsa_in(t), s);
}
static bool wsa_p_iface_array(const struct ain_type *t, int s)
{
	(void)s;
	return t->data == AIN_ARRAY && t->rank <= 1 && wsa_in(t) && wsa_in(t)->data == AIN_IFACE;
}

/* As wsa_fill_member_array, the page recording an element of es slots
 * (es 0: no layout recorded). */
static int wsa_fill_member_layout(int obj, int m, const int *vals, int n, int es)
{
	int a = wsa_fill_member_array(obj, m, vals, n);
	struct page *p = wsa_array(a);
	if (p && es > 1) {
		p->array.elem_slots = es;
		p->array.struct_type = es;
	}
	return a;
}

static void wsa_sh16(void)
{
	int sno, m, isno, im;
	if (!wsa_find(wsa_p_opt_wrap_array, &sno, &m))
		xc_env_fail("no struct with an array<option<wrap<struct>>> member");
	if (!wsa_find(wsa_p_iface_array, &isno, &im))
		xc_env_fail("no struct with an array<interface> member");
	const struct ain_type *et = ain->structures[sno].members[m].type.array_type;
	int es = ss_type_slot_count(et);
	if (es != 2)
		xc_env_fail("the option element does not take two slots");
	if (ss_type_slot_count(ain->structures[isno].members[im].type.array_type) != 2)
		xc_env_fail("the interface element does not take two slots");
	int inner = et->array_type->struc;
	xc_ready();
	/* with the layout: a value element and a none element over one value */
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int o1 = alloc_struct(inner), o0 = alloc_struct(inner);
	int sa = wsa_fill_member_layout(src, m, (int[]){ o1, 0, -1, 1 }, 4, es);
	heap_ref(o0); /* a second holder */
	int da = wsa_fill_member_layout(dst, m, (int[]){ o0, 0 }, 2, es);
	heap_ref(da); /* the case's own reference */
	int r1 = HEAP_REF(o1), r0 = HEAP_REF(o0), dr = HEAP_REF(da);
	heap_struct_assign(dst, src);
	int a = sas_v(dst)[m].i;
	struct page *p = wsa_array(a);
	printf("  SH16 %s.%s with the layout: %s (source %s): (%s, %d) (%d, %d), elem_slots %d; old array %s\n",
	       ain->structures[sno].name, ain->structures[sno].members[m].name, wsa_desc(a), wsa_desc(sa),
	       p && p->nr_vars == 4 ? wsa_desc(p->values[0].i) : "-", p && p->nr_vars == 4 ? p->values[1].i : -9,
	       p && p->nr_vars == 4 ? p->values[2].i : -9, p && p->nr_vars == 4 ? p->values[3].i : -9,
	       p ? p->array.elem_slots : -9, wsa_desc(da));
	XC_CHECK(p && a != sa && p->nr_vars == 4 && p->array.elem_slots == es, "SH16 the destination's array is %s, want a "
		 "new array page of four slots with the layout", wsa_desc(a));
	if (p && p->nr_vars == 4)
		XC_CHECK(p->values[0].i == o1 && HEAP_REF(o1) == r1 + 1 && p->values[1].i == 0 && p->values[2].i == -1
			 && p->values[3].i == 1, "SH16 the elements are (%s, %d) (%d, %d), want (the source's object retained "
			 "once more, 0) (-1, 1)", wsa_desc(p->values[0].i), p->values[1].i, p->values[2].i, p->values[3].i);
	XC_CHECK(HEAP_REF(da) == dr - 1 && HEAP_REF(o0) == r0, "SH16 the old array %s (ref was %d), want released once",
		 wsa_desc(da), dr);
	heap_unref(da);
	XC_CHECK(HEAP_REF(o0) == r0 - 1, "SH16 the old element %s, want released once with its array", wsa_desc(o0));
	heap_unref(dst);
	XC_CHECK(HEAP_REF(o1) == r1, "SH16 after the destination went the object is %s, want ref %d", wsa_desc(o1), r1);
	/* without the layout recorded: copied as before */
	int src2 = alloc_struct(sno), dst2 = alloc_struct(sno), o2 = alloc_struct(inner);
	int sa2 = wsa_fill_member_layout(src2, m, (int[]){ o2, 0 }, 2, 0);
	int r2 = HEAP_REF(o2);
	heap_struct_assign(dst2, src2);
	struct page *p2 = wsa_array(sas_v(dst2)[m].i);
	int x = p2 && p2->nr_vars == 2 ? p2->values[0].i : -9;
	printf("  SH16 without the layout: %s (source %s): %s, %d (object %s)\n", wsa_desc(sas_v(dst2)[m].i), wsa_desc(sa2),
	       wsa_desc(x), p2 && p2->nr_vars == 2 ? p2->values[1].i : -9, wsa_desc(o2));
	XC_CHECK(p2 && sas_v(dst2)[m].i != sa2 && x != o2 && wsa_is_obj(x, inner) && p2->values[1].i == 0
		 && HEAP_REF(o2) == r2, "SH16 without the layout: want a new array holding a new object, as before");
	/* an array of interfaces with the layout */
	int isrc = alloc_struct(isno), idst = alloc_struct(isno);
	int ri = ri_plain_struct();
	int o3 = alloc_struct(ri), other = alloc_struct(ri);
	int ia = wsa_fill_member_layout(isrc, im, (int[]){ o3, other }, 2, 2);
	int r3 = HEAP_REF(o3), rx = HEAP_REF(other);
	heap_struct_assign(idst, isrc);
	struct page *p3 = wsa_array(sas_v(idst)[im].i);
	printf("  SH16 %s.%s: %s (source %s): %s, offset %d (other %s)\n", ain->structures[isno].name,
	       ain->structures[isno].members[im].name, wsa_desc(sas_v(idst)[im].i), wsa_desc(ia),
	       p3 && p3->nr_vars == 2 ? wsa_desc(p3->values[0].i) : "-", p3 && p3->nr_vars == 2 ? p3->values[1].i : -9,
	       wsa_desc(other));
	XC_CHECK(p3 && sas_v(idst)[im].i != ia && p3->nr_vars == 2 && p3->values[0].i == o3 && HEAP_REF(o3) == r3 + 1,
		 "SH16 interfaces: want a new array holding the source's object retained once more");
	XC_CHECK(p3 && p3->nr_vars == 2 && p3->values[1].i == other && HEAP_REF(other) == rx,
		 "SH16 interfaces: the offset %d (other ref %d, was %d), want moved and not retained",
		 p3 && p3->nr_vars == 2 ? p3->values[1].i : -9, HEAP_REF(other), rx);
}

/* --- SH17 a typed array page in an array-of-wraps member ------------------ */
static void wsa_sh17(void)
{
	int br = sas_struct("BuffResult"), be = sas_struct("BuffEffect");
	int m = wsa_member(br, "m_buffs");
	xc_ready();
	int src = alloc_struct(br), dst = alloc_struct(br), o = alloc_struct(be);
	struct page *ip = alloc_page(ARRAY_PAGE, AIN_ARRAY_INT, 1);
	ip->array.rank = 1;
	ip->array.struct_type = -1;
	ip->values[0].i = o; /* a number that is a live page slot */
	int ia = heap_alloc_page(ip);
	int old = sas_v(src)[m].i;
	sas_v(src)[m].i = ia;
	if (old > 0)
		heap_unref(old);
	int ro = HEAP_REF(o);
	heap_struct_assign(dst, src);
	int a = sas_v(dst)[m].i;
	struct page *p = wsa_array(a);
	printf("  SH17 an int array page in m_buffs: %s (source %s): %d (object %s)\n", wsa_desc(a), wsa_desc(ia),
	       p && p->nr_vars == 1 ? p->values[0].i : -9, wsa_desc(o));
	XC_CHECK(p && a != ia && p->a_type == AIN_ARRAY_INT && p->nr_vars == 1 && p->values[0].i == o && HEAP_REF(o) == ro,
		 "SH17 want a new int array holding the number, the object not retained (ref %d, was %d)", HEAP_REF(o), ro);
	heap_unref(dst);
	XC_CHECK(HEAP_REF(o) == ro, "SH17 after the destination went the object's count is %d, want %d", HEAP_REF(o), ro);
}

/* --- SH18 Array.Copy, the older path -------------------------------------- */
static void wsa_sh18(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_opt_wrap_struct, &sno, &m))
		xc_env_fail("no struct with an option<wrap<struct>> member");
	int lib = fo_find_lib("Array");
	int copy = fo_find_fn(lib, "Copy", 2, 0, 0);
	if (copy < 0)
		xc_env_fail("no Array.Copy with two arguments");
	int inner = ri_plain_struct();
	xc_ready();
	int v = alloc_struct(sno), obj = alloc_struct(inner), e0 = alloc_struct(sno);
	sas_v(v)[m].i = obj;
	sas_v(v)[m + 1].i = 0;
	struct page *sp_ = alloc_page(ARRAY_PAGE, AIN_ARRAY_STRUCT, 1);
	sp_->array.rank = 1;
	sp_->array.struct_type = sno;
	sp_->values[0].i = v;
	int sarr = heap_alloc_page(sp_);
	struct page *dp = alloc_page(ARRAY_PAGE, AIN_ARRAY_STRUCT, 1);
	dp->array.rank = 1;
	dp->array.struct_type = sno;
	dp->values[0].i = e0;
	int darr = heap_alloc_page(dp);
	int oref = HEAP_REF(obj);
	int sp = stack_ptr;
	stack_push(darr);
	stack_push(sarr);
	hll_call(lib, copy, 2);
	stack_ptr = sp;
	struct page *p = wsa_array(darr);
	int e = p && p->nr_vars == 1 ? p->values[0].i : -9;
	int x = wsa_is_obj(e, sno) ? sas_v(e)[m].i : -9;
	printf("  SH18 Copy of %s values (%s): element %s, payload %s (object %s)\n", ain->structures[sno].name,
	       ain->structures[sno].members[m].name, wsa_desc(e), wsa_desc(x), wsa_desc(obj));
	XC_CHECK(wsa_is_obj(e, sno) && e != v && x == obj && HEAP_REF(obj) == oref + 1, "SH18 the element's payload is %s, "
		 "want the source's object retained once more", wsa_desc(x));
}

/* --- SH19 a destination that comes to hold itself (printed only) ---------- */
/* Only the leak is printed; the case checks that it ran (S an object of its
 * struct after both assignments). */
static void wsa_sh19(void)
{
	int sno, m;
	if (!wsa_find(wsa_p_self, &sno, &m))
		xc_env_fail("no struct with a member that holds an object of its own struct");
	const struct ain_type *t = &ain->structures[sno].members[m].type;
	xc_ready();
	int s = alloc_struct(sno), tt = alloc_struct(sno), u = alloc_struct(sno);
	heap_ref(s); /* T's reference */
	if (t->data == AIN_ARRAY) {
		wsa_fill_member_array(tt, m, (int[]){ s }, 1);
	} else {
		if (sas_v(tt)[m].i > 0)
			heap_unref(sas_v(tt)[m].i);
		sas_v(tt)[m].i = s;
		if (t->data == AIN_OPTION)
			sas_v(tt)[m + 1].i = 0;
	}
	heap_ref(s); /* the case's own reference */
	int r0 = HEAP_REF(s);
	heap_struct_assign(s, tt);
	int r1 = HEAP_REF(s);
	heap_struct_assign(s, u);
	int r2 = HEAP_REF(s);
	printf("  SH19 %s.%s: S %d, ref %d; after S = T (S then holds itself) %d; after S = U %d, %d if the release of "
	       "its old member were not lost (%d lost)\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
	       s, r0, r1, r2, r1 - 1, r2 - (r1 - 1));
	XC_CHECK(wsa_is_obj(s, sno), "SH19 S is %s after the assignments, want an object of its struct", wsa_desc(s));
}

/* --- bytecode ------------------------------------------------------------- */

/* Calls fno (a method of obj, or a function when obj < 0) with the arguments
 * borrowed (the caller keeps its references, as for vm_call); returns the
 * first result slot (or -999) and the second in *second. */
static int wsa_call(int fno, int obj, int nargs, const int *args, int *second)
{
	int sp = stack_ptr, csp = call_stack_ptr;
	size_t ip = instr_ptr;
	if (obj >= 0)
		stack_push(obj);
	for (int i = 0; i < nargs; i++)
		stack_push(args[i]);
	function_call_args_borrowed = true;
	if (obj >= 0)
		method_call(fno, VM_RETURN);
	else
		function_call(fno, VM_RETURN);
	function_call_args_borrowed = false;
	vm_execute();
	instr_ptr = ip;
	XC_CHECK(call_stack_ptr == csp, "%s: call stack %d != %d", ain->functions[fno].name, call_stack_ptr, csp);
	int r = stack_ptr > sp ? stack[sp].i : -999;
	if (second)
		*second = stack_ptr > sp + 1 ? stack[sp + 1].i : -999;
	stack_ptr = sp;
	return r;
}

/* NEW sno, ctor with the arguments borrowed: a new object with one
 * reference, the caller's. */
static int wsa_new(int sno, int ctor, int nargs, const int *args)
{
	int o = alloc_struct(sno);
	heap_ref(o);
	wsa_call(ctor, o, nargs, args, NULL);
	if (heap_index_valid(o) && HEAP_REF(o) > 1)
		heap_unref(o);
	return o;
}

static int wsa_get(int obj, const char *fn) { return wsa_call(wsa_fn(fn, 0), obj, 0, NULL, NULL); }

static void wsa_drop(int slot)
{
	if (slot > 1 && heap_index_valid(slot))
		heap_unref(slot);
}

static int wsa_bits(float f)
{
	union vm_value v;
	v.f = f;
	return v.i;
}

/* A BuffEffect made by its constructor (test strings; turn 3, param 0.5). */
static int wsa_buff_effect(void)
{
	int be = sas_struct("BuffEffect");
	int s1 = sas_str("wsa-skill"), s2 = sas_str("wsa-group");
	int e = wsa_new(be, wsa_fn("BuffEffect@0", 5), 5, (int[]){ s1, s2, 0, wsa_bits(0.5f), 3 });
	heap_unref(s1);
	heap_unref(s2);
	return e;
}

static int wsa_buff_result(int e)
{
	int br = sas_struct("BuffResult");
	int b = wsa_new(br, wsa_fn("BuffResult@0", 0), 0, NULL);
	heap_ref(e);
	wsa_fill_member_array(b, wsa_member(br, "m_buffs"), (int[]){ e }, 1);
	return b;
}

static void wsa_buff_set_case(const char *id, bool initialized)
{
	struct wsa_ar t = wsa_ar_types();
	int br = sas_struct("BuffResult");
	int mb = wsa_member(br, "m_buffs");
	int set = wsa_fn("ActionResult@Buff::set", 1);
	int init = wsa_fn("ActionResult@2", 0);
	xc_ready();
	int ar = wsa_new_ar(&t, -1);
	if (initialized)
		wsa_call(init, ar, 0, NULL, NULL);
	int old = sas_v(ar)[t.buff].i;
	XC_CHECK(initialized ? wsa_is_obj(old, br) : old == -1, "%s the result's <Buff> is %s before the setter", id,
		 wsa_desc(old));
	int e = wsa_buff_effect();
	int b = wsa_buff_result(e);
	int er = HEAP_REF(e);
	wsa_call(set, ar, 1, (int[]){ b }, NULL);
	int nb = sas_v(ar)[t.buff].i;
	struct page *p = wsa_is_obj(nb, br) ? wsa_array(sas_v(nb)[mb].i) : NULL;
	printf("  %s <Buff> %s -> %s (given %s): m_buffs[0] %s (effect %s)\n", id, wsa_desc(old), wsa_desc(nb), wsa_desc(b),
	       p && p->nr_vars > 0 ? wsa_desc(p->values[0].i) : "-", wsa_desc(e));
	if (initialized)
		XC_CHECK(nb == old, "%s the member changed its object (%s -> %s)", id, wsa_desc(old), wsa_desc(nb));
	else
		XC_CHECK(wsa_is_obj(nb, br) && nb != b, "%s the member is %s, want a new BuffResult", id, wsa_desc(nb));
	XC_CHECK(p && p->nr_vars == 1 && p->values[0].i == e && HEAP_REF(e) == er + 1,
		 "%s the member's m_buffs does not hold the given BuffEffect retained once more", id);
}

static void wsa_sb1(void) { wsa_buff_set_case("SB1", true); }
static void wsa_sb2(void) { wsa_buff_set_case("SB2", false); }

static void wsa_sb3(void)
{
	int sfc = sas_struct("StatusEffectFrameCreator"), fic = sas_struct("FrameInfoCollection"),
	    fi = sas_struct("FrameInfo");
	int mf = wsa_member(sfc, "m_frames"), mc = wsa_member(fic, "m_shakeFrameCache"), mo = wsa_member(fic, "m_frames");
	int ctor = wsa_fn("StatusEffectFrameCreator@0", 2);
	int init = wsa_fn("FrameInfoCollection@2", 0);
	/* the creator's own collection is made by NEW, whose constructor reads
	 * the game's EX file */
	const char *game = getenv("XS4_GAME");
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/dohnadohnaEx.ex", game ? game : ".");
	struct ex *ex = game ? ex_read_file(path) : NULL;
	if (!ex)
		xc_env_fail("no EX file in XS4_GAME");
	probe_mainex_set(ex);
	probe_step_budget = 400000000UL;
	xc_ready();
	int src = alloc_struct(fic);
	wsa_call(init, src, 0, NULL, NULL);
	int f1 = alloc_struct(fi), f2 = alloc_struct(fi);
	wsa_fill_member_array(src, mc, (int[]){ f1, f2 }, 2);
	int r1 = HEAP_REF(f1), r2 = HEAP_REF(f2);
	int c = wsa_new(sfc, ctor, 2, (int[]){ -1, src });
	int d = sas_v(c)[mf].i;
	struct page *p = wsa_is_obj(d, fic) ? wsa_array(sas_v(d)[mc].i) : NULL;
	printf("  SB3 m_frames %s (source %s): cache %s, %s (frames %s, %s); its m_frames %s (source's %s)\n", wsa_desc(d),
	       wsa_desc(src), p && p->nr_vars > 0 ? wsa_desc(p->values[0].i) : "-",
	       p && p->nr_vars > 1 ? wsa_desc(p->values[1].i) : "-", wsa_desc(f1), wsa_desc(f2),
	       wsa_is_obj(d, fic) ? wsa_desc(sas_v(d)[mo].i) : "-", wsa_desc(sas_v(src)[mo].i));
	XC_CHECK(wsa_is_obj(d, fic) && d != src, "SB3 the creator's collection is %s, want its own object", wsa_desc(d));
	XC_CHECK(p && p->nr_vars == 2 && p->values[0].i == f1 && p->values[1].i == f2 && HEAP_REF(f1) == r1 + 1
		 && HEAP_REF(f2) == r2 + 1, "SB3 the cache does not hold the source's frames retained once more");
	if (wsa_is_obj(d, fic) && sas_v(src)[mo].i > 0)
		XC_CHECK(sas_v(d)[mo].i != sas_v(src)[mo].i, "SB3 its m_frames is the source's object (a value member)");
}

/* --- the battle (needs XS4_SHARE_IMAGE) ----------------------------------- */
struct wsa_world {
	int lg;
	int units[8], nunits;
	int hp_item, mp_item, vp_item, revive_item;
	int revive_type, revive_usable;
};

static int wsa_param(int unit, const char *getter)
{
	int pp = wsa_get(unit, getter);
	int v = wsa_get(pp, "PlayerParam@Value::get");
	wsa_drop(pp);
	return v;
}

static void wsa_set_param(int unit, const char *getter, int v)
{
	int pp = wsa_get(unit, getter);
	wsa_call(wsa_fn("PlayerParam@Value::set", 1), pp, 1, (int[]){ v }, NULL);
	wsa_drop(pp);
}

static int wsa_max(int unit, const char *getter)
{
	int pp = wsa_get(unit, getter);
	int v = wsa_get(pp, "PlayerParam@Max::get");
	wsa_drop(pp);
	return v;
}

/* The Player of a unit (BattlePlayer@Player::get gives an option). */
static int wsa_player(int unit)
{
	int flag = -999;
	int p = wsa_call(wsa_fn("BattlePlayer@Player::get", 0), unit, 0, NULL, &flag);
	return flag == 0 ? p : -1;
}

/* Half HP, no MP, no VP (hp0: 0 HP) for every unit, through its Player. */
static void wsa_damage(struct wsa_world *w, bool hp0)
{
	for (int i = 0; i < w->nunits; i++) {
		int pl = wsa_player(w->units[i]);
		if (pl <= 0)
			continue;
		wsa_set_param(pl, "Player@Hp::get", hp0 ? 0 : wsa_max(pl, "Player@Hp::get") / 2);
		wsa_set_param(pl, "Player@Mp::get", 0);
		wsa_set_param(pl, "Player@Voltage::get", 0);
		wsa_drop(pl);
	}
}

static int wsa_int_member(int obj, const char *name)
{
	return sas_v(obj)[wsa_member(heap[obj].page->index, name)].i;
}

static void wsa_world(struct wsa_world *w)
{
	const char *img = getenv("XS4_SHARE_IMAGE");
	if (!img || !img[0])
		xc_env_fail("XS4_SHARE_IMAGE is not set (the case list leaves these cases out then)");
	const char *game = getenv("XS4_GAME");
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/dohnadohnaEx.ex", game ? game : ".");
	struct ex *ex = game ? ex_read_file(path) : NULL;
	if (!ex)
		xc_env_fail("no EX file in XS4_GAME");
	sasb_setup();
	char dst[PATH_MAX];
	snprintf(dst, sizeof dst, "%s/share.asd", sp_dir);
	FILE *in = fopen(img, "rb"), *out = fopen(dst, "wb");
	if (!in || !out)
		xc_env_fail("cannot copy the image");
	char buf[65536];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, in)) > 0)
		fwrite(buf, 1, n, out);
	fclose(in);
	fclose(out);
	struct rsave *rs = ri_read_rsave("share.asd");
	if (!rs)
		xc_env_fail("cannot read the image's key");
	char key[256];
	snprintf(key, sizeof key, "%s", rs->key);
	rsave_free(rs);
	probe_step_budget = 400000000UL;
	probe_mainex_set(ex);
	if (!vm_load_image(key, "share.asd"))
		xc_env_fail("the image was not read back");
	/* from here on a crash in the script is a failed case */
	xc_ready();
	memset(w, 0, sizeof *w);
	w->lg = wsa_call(wsa_fn("local", 0), -1, 0, NULL, NULL);
	if (!wsa_is_obj(w->lg, sas_struct("LocalGame")))
		xc_env_fail("no LocalGame in the image");
	/* a battle without enemies, made by the script */
	struct page *ids = alloc_array(1, &(union vm_value){ .i = 0 }, AIN_ARRAY_STRING, -1, false);
	int ida = heap_alloc_page(ids);
	wsa_call(wsa_fn_arg("LocalGame@CreateBattleContext", 1, 0, AIN_ARRAY, -1), w->lg, 1, (int[]){ ida }, NULL);
	wsa_drop(ida);
	int bc = wsa_get(w->lg, "LocalGame@BattleContext::get");
	if (!wsa_is_obj(bc, sas_struct("BattleContext")))
		xc_env_fail("the script made no battle");
	int coll = wsa_call(wsa_fn("BattleContext@GetPlayers", 1), bc, 1, (int[]){ 0 }, NULL);
	struct page *up = wsa_is_obj(coll, sas_struct("BattlePlayerCollection"))
		? wsa_array(wsa_int_member(coll, "m_player")) : NULL;
	for (int i = 0; up && i < up->nr_vars && w->nunits < 8; i++)
		if (wsa_is_obj(up->values[i].i, sas_struct("BattlePlayer")))
			w->units[w->nunits++] = up->values[i].i;
	if (!w->nunits)
		xc_env_fail("the battle has no units on the player's side");
	/* the items, by what the script computes for them on the first unit */
	int pl = wsa_player(w->units[0]);
	if (pl <= 0)
		xc_env_fail("the first unit has no Player");
	wsa_damage(w, false);
	int res = wsa_call(wsa_fn("resources", 0), -1, 0, NULL, NULL);
	int items = wsa_get(res, "Resources@Items::get");
	struct page *ip = wsa_is_obj(items, sas_struct("ItemCollection")) ? wsa_array(wsa_int_member(items, "m_items")) : NULL;
	if (!ip)
		xc_env_fail("no item list");
	int piuc = sas_struct("PlayerItemUsingContext"), ctor = wsa_fn("PlayerItemUsingContext@0", 3);
	int total = 0, normal = 0;
	w->hp_item = w->mp_item = w->vp_item = w->revive_item = -1;
	w->revive_type = -9;
	for (int i = 0; i < ip->nr_vars; i++) {
		int it = ip->values[i].i;
		if (!wsa_is_obj(it, sas_struct("Item")))
			continue;
		total++;
		int type = wsa_get(it, "Item@Type::get");
		int usable = wsa_get(it, "Item@IsBattleUsable::get");
		int revive = wsa_get(it, "Item@IsReviveItem::get");
		/* a revive item; one of type 0 (the branch this change is about) first */
		if (revive && (w->revive_item < 0 || (w->revive_type != 0 && type == 0))) {
			w->revive_item = it;
			w->revive_type = type;
			w->revive_usable = usable;
		}
		if (type != 0 || !usable)
			continue;
		normal++;
		int c = wsa_new(piuc, ctor, 3, (int[]){ it, pl, 0 });
		int hp = wsa_int_member(c, "<Hp>"), mp = wsa_int_member(c, "<Mp>"), vp = wsa_int_member(c, "<Voltage>");
		wsa_drop(c);
		if (hp > 0 && !revive && w->hp_item < 0)
			w->hp_item = it;
		if (mp > 0 && w->mp_item < 0)
			w->mp_item = it;
		if (vp > 0 && w->vp_item < 0)
			w->vp_item = it;
	}
	wsa_drop(pl);
	printf("  battle: %d unit(s) on the player's side; %d item(s), %d of type 0 usable in battle; items (index) HP %d, "
	       "MP %d, VP %d, revive %d (type %d, usable in battle %d)\n", w->nunits, total, normal,
	       w->hp_item > 0 ? wsa_int_member(w->hp_item, "<Index>") : -1,
	       w->mp_item > 0 ? wsa_int_member(w->mp_item, "<Index>") : -1,
	       w->vp_item > 0 ? wsa_int_member(w->vp_item, "<Index>") : -1,
	       w->revive_item > 0 ? wsa_int_member(w->revive_item, "<Index>") : -1, w->revive_type, w->revive_usable);
}

/* One use of item by unit user, the battle's way (ItemAction@0, which runs
 * ItemAction@CreateTargets), then Apply on every target. getter is the
 * parameter the case reads. Returns how many targets' parameter rose; *n the
 * number of targets, *same how many results targeted the unit itself, *alive
 * (when not NULL) how many targets are alive after Apply. */
static int wsa_use(int user, int item, const char *getter, const char *result_getter, const char *id, bool print,
		   int *n, int *same, int *exact, int *alive)
{
	int ia = wsa_new(sas_struct("ItemAction"), wsa_fn("ItemAction@0", 2), 2, (int[]){ user, item });
	int tc = wsa_get(ia, "ItemAction@Targets::get");
	int all = wsa_get(tc, "ActionTargetCollection@GetAllInstances");
	struct page *tp = wsa_array(all);
	int risen = 0;
	*n = *same = *exact = 0;
	if (alive)
		*alive = 0;
	for (int i = 0; tp && i < tp->nr_vars; i++) {
		int at = tp->values[i].i;
		int unit = wsa_get(at, "ActionTarget@Player::get");
		int res = wsa_get(at, "ActionTarget@Result::get");
		int pl = wsa_player(unit);
		int before = pl > 0 ? wsa_param(pl, getter) : -999999;
		int amount = wsa_get(res, result_getter);
		int mt = wsa_is_obj(res, sas_struct("ActionResult")) ? wsa_int_member(res, "m_target") : -9;
		/* where the result goes when it is not the unit (printed only) */
		int other = print && mt != unit && wsa_is_obj(mt, sas_struct("BattlePlayer")) ? wsa_player(mt) : -1;
		int obefore = other > 0 ? wsa_param(other, getter) : -999999;
		wsa_call(wsa_fn("ActionResult@Apply", 0), res, 0, NULL, NULL);
		int after = pl > 0 ? wsa_param(pl, getter) : -999999;
		if (other > 0) {
			printf("  %s target %d: the result's m_target %s has the Player %s, %s %d -> %d\n", id, i, wsa_desc(mt),
			       wsa_desc(other), getter, obefore, wsa_param(other, getter));
			wsa_drop(other);
		}
		if (alive)
			*alive += wsa_get(unit, "BattlePlayer@IsAlive::get") == 1;
		/* the result added and held to the maximum (PlayerParam@Value::set) */
		int want = before + amount, mx = pl > 0 ? wsa_max(pl, getter) : 0;
		if (want > mx)
			want = mx;
		*exact += pl > 0 && after == want;
		if (print)
			printf("  %s target %d: unit %s, result's m_target %s, result %d, %s %d -> %d\n", id, i, wsa_desc(unit),
			       wsa_desc(mt), amount, getter, before, after);
		(*n)++;
		*same += mt == unit;
		risen += after > before;
		wsa_drop(pl);
		wsa_drop(unit);
		wsa_drop(res);
	}
	wsa_drop(all);
	wsa_drop(tc);
	wsa_drop(ia);
	return risen;
}

static void wsa_item_case(const char *id, int which, const char *getter, const char *result_getter, bool hp0)
{
	struct wsa_world w;
	wsa_world(&w);
	if (which == 3)
		printf("  %s revive item of type %d (%s)\n", id, w.revive_type,
		       w.revive_type == 0 ? "PlayerItemUsingContext, the branch with the whole result assigned"
		       : "BattleItemUsingContext::Calc, the other branch");
	int item = which == 0 ? w.hp_item : which == 1 ? w.mp_item : which == 2 ? w.vp_item : w.revive_item;
	XC_CHECK(item > 0, "%s no item of that kind in the item list", id);
	if (item <= 0)
		return;
	wsa_damage(&w, hp0);
	int n = 0, same = 0, risen = 0, exact = 0, alive = 0, u;
	/* the first unit from which the item reaches a target (an item for a
	 * unit of one's own side reaches the one in front of the user) */
	for (u = 0; u < w.nunits && n == 0; u++)
		risen = wsa_use(w.units[u], item, getter, result_getter, id, true, &n, &same, &exact, &alive);
	printf("  %s used by unit %d (order %d): %d target(s), %d targeting the unit itself, %d risen\n", id, u - 1,
	       wsa_get(w.units[u - 1], "BattlePlayer@Order::get"), n, same, risen);
	XC_CHECK(n > 0, "%s the item found no target", id);
	XC_CHECK(same == n, "%s %d of %d result(s) target another object than the unit", id, n - same, n);
	XC_CHECK(risen == n, "%s %d of %d target(s) did not rise", id, n - risen, n);
	/* VP is added with the buffs' ratio (ActionResult@ApplyDamage): rise only */
	if (which != 2)
		XC_CHECK(exact == n, "%s %d of %d target(s) did not get exactly the result", id, n - exact, n);
	if (hp0) {
		for (int i = 0; i < w.nunits; i++)
			printf("  %s unit %d alive %d\n", id, i, wsa_get(w.units[i], "BattlePlayer@IsAlive::get"));
		XC_CHECK(alive == n, "%s %d of %d target(s) are not alive after the revive item", id, n - alive, n);
	}
}

static void wsa_sb4(void) { wsa_item_case("SB4", 0, "Player@Hp::get", "ActionResult@Hp::get", false); }
static void wsa_sb5(void) { wsa_item_case("SB5", 1, "Player@Mp::get", "ActionResult@Mp::get", false); }
static void wsa_sb6(void) { wsa_item_case("SB6", 2, "Player@Voltage::get", "ActionResult@Voltage::get", false); }

static void wsa_sb7(void) { wsa_item_case("SB7", 3, "Player@Hp::get", "ActionResult@Hp::get", true); }

/* Control: a skill's way (the values set on the unit's own result). */
static void wsa_sb8(void)
{
	struct wsa_world w;
	wsa_world(&w);
	wsa_damage(&w, false);
	int unit = w.units[0], pl = wsa_player(unit);
	int before = wsa_param(pl, "Player@Hp::get");
	int ar = wsa_new(sas_struct("ActionResult"), wsa_fn("ActionResult@0", 1), 1, (int[]){ unit });
	wsa_call(wsa_fn("ActionResult@Hp::set", 1), ar, 1, (int[]){ 50 }, NULL);
	wsa_call(wsa_fn("ActionResult@Apply", 0), ar, 0, NULL, NULL);
	int after = wsa_param(pl, "Player@Hp::get");
	printf("  SB8 skill's way: HP %d -> %d (result 50, m_target %s, unit %s)\n", before, after,
	       wsa_desc(wsa_int_member(ar, "m_target")), wsa_desc(unit));
	XC_CHECK(after == before + 50, "SB8 HP %d -> %d, want +50", before, after);
	wsa_drop(ar);
	wsa_drop(pl);
}

/* Control: the map's way. */
static void wsa_sb9(void)
{
	struct wsa_world w;
	wsa_world(&w);
	XC_CHECK(w.hp_item > 0, "SB9 no HP item");
	if (w.hp_item <= 0)
		return;
	wsa_damage(&w, false);
	int pl = wsa_player(w.units[0]);
	int stock = wsa_get(w.lg, "LocalGame@ItemStock::get");
	int idv = wsa_get(w.hp_item, "Item@Id::get");
	wsa_call(wsa_fn("ItemStock@Add", 1), stock, 1, (int[]){ idv }, NULL);
	int before = wsa_param(pl, "Player@Hp::get");
	int flag = -999;
	int ctx = wsa_call(wsa_fn_arg("LocalGame@UseItem", 2, 1, AIN_WRAP, sas_struct("Player")), w.lg, 2,
			   (int[]){ w.hp_item, pl }, &flag);
	int after = wsa_param(pl, "Player@Hp::get");
	printf("  SB9 map's way: HP %d -> %d (context %s, flag %d)\n", before, after, wsa_desc(ctx), flag);
	XC_CHECK(after > before, "SB9 HP %d -> %d, want it to rise", before, after);
	wsa_drop(ctx);
	wsa_drop(idv);
	wsa_drop(stock);
	wsa_drop(pl);
}

static void wsa_sb10(void)
{
	struct wsa_world w;
	wsa_world(&w);
	XC_CHECK(w.hp_item > 0, "SB10 no HP item");
	if (w.hp_item <= 0)
		return;
	int ps = sas_struct("Player");
	int refs0[8], bp0 = 0, p0 = 0, healed = 0, uses = 0, user = -1;
	size_t live0 = 0;
	for (int u = 0; u < w.nunits && user < 0; u++) {
		int n, same, exact;
		wsa_damage(&w, false);
		wsa_use(w.units[u], w.hp_item, "Player@Hp::get", "ActionResult@Hp::get", "SB10", false, &n, &same, &exact,
			NULL);
		if (n > 0)
			user = w.units[u];
	}
	XC_CHECK(user > 0, "SB10 the item reaches no target from any unit");
	if (user <= 0)
		return;
	for (int k = 0; k < 50; k++) {
		wsa_damage(&w, false);
		int n, same, exact;
		int risen = wsa_use(user, w.hp_item, "Player@Hp::get", "ActionResult@Hp::get", "SB10", k == 0, &n, &same,
				    &exact, NULL);
		healed += n > 0 && risen == n && same == n && exact == n;
		uses++;
		if (k == 0) {
			for (int i = 0; i < w.nunits; i++)
				refs0[i] = HEAP_REF(w.units[i]);
			bp0 = wsa_unit_pages();
			p0 = wsa_pages(ps);
			live0 = live_slots();
		}
	}
	int bad = 0;
	for (int i = 0; i < w.nunits; i++)
		bad += HEAP_REF(w.units[i]) != refs0[i];
	/* The live slots and the Player pages grow with every use by the same
	 * amount before the change and after it (objects that stay after each
	 * action; not this change's): measured before the change, one Player
	 * page and 20 live slots per use, with the engine image XS4_SHARE_IMAGE
	 * named for that measurement (another image needs it measured again).
	 * They are held to that, not to 0. */
	int pgrow = wsa_pages(ps) - p0;
	long lgrow = (long)live_slots() - (long)live0;
	printf("  SB10 %d use(s), %d healed every target; BattlePlayer pages with a Player %d -> %d, Player pages %d -> %d, "
	       "live %zu -> %zu, %d unit(s) with another count\n", uses, healed, bp0, wsa_unit_pages(), p0, wsa_pages(ps),
	       live0, live_slots(), bad);
	XC_CHECK(healed == uses, "SB10 %d of %d use(s) did not heal every target", uses - healed, uses);
	XC_CHECK(bad == 0, "SB10 %d unit(s) changed their count", bad);
	XC_CHECK(wsa_unit_pages() == bp0, "SB10 BattlePlayer pages with a Player %d -> %d", bp0, wsa_unit_pages());
	XC_CHECK(pgrow <= (uses - 1) && lgrow <= 20L * (uses - 1), "SB10 over %d use(s) the Player pages grew by %d (at "
		 "most %d) and the live slots by %ld (at most %d)", uses - 1, pgrow, uses - 1, lgrow, 20 * (uses - 1));
}

static int test_struct_assign_share(void)
{
	static const struct xc_case cases[] = {
		{ "SH1", wsa_sh1 }, { "SH2", wsa_sh2 }, { "SH3", wsa_sh3 }, { "SH4", wsa_sh4 }, { "SH5", wsa_sh5 },
		{ "SH6", wsa_sh6 }, { "SH7", wsa_sh7 }, { "SH8", wsa_sh8 }, { "SH9", wsa_sh9 }, { "SH10", wsa_sh10 },
		{ "SH11", wsa_sh11 }, { "SH12", wsa_sh12 }, { "SH13", wsa_sh13 }, { "SH14", wsa_sh14 }, { "SH15", wsa_sh15 },
		{ "SH16", wsa_sh16 }, { "SH17", wsa_sh17 }, { "SH18", wsa_sh18 }, { "SH19", wsa_sh19 },
		{ "SB1", wsa_sb1 }, { "SB2", wsa_sb2 }, { "SB3", wsa_sb3 },
		/* last: left out without XS4_SHARE_IMAGE */
		{ "SB4", wsa_sb4 }, { "SB5", wsa_sb5 }, { "SB6", wsa_sb6 }, { "SB7", wsa_sb7 }, { "SB8", wsa_sb8 },
		{ "SB9", wsa_sb9 }, { "SB10", wsa_sb10 },
	};
	const char *img = getenv("XS4_SHARE_IMAGE");
	const bool given = img && img[0];
	int n = (int)(sizeof cases / sizeof cases[0]);
	if (!given)
		n -= 7;
	printf("STRUCT-ASSIGN-SHARE image (XS4_SHARE_IMAGE): %s\n",
	       given ? "given" : "not given; SB4..SB10 are not run and not counted");
	return xc_run("STRUCT-ASSIGN-SHARE", cases, n, 240);
}
