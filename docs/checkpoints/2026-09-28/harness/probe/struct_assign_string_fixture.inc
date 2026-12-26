/* struct-assign-string: a v14 struct copied whole (SR_ASSIGN ->
 * heap_struct_assign -> copy_page, the same copy_page for an uninitialized
 * member) keeps a string payload of an option or a wrap member a string.
 *
 * Original (static disassembly of the executable of the release this port
 * runs; never run). SR_ASSIGN (0x4e -> 0x66f650) assigns the source object
 * into the destination object member by member (0x681820 -> 0x656d60 for
 * each member):
 *   - string (0x656e4f): the text is written into the destination's own
 *     string object;
 *   - option (0x656da8..0x656e35): the flag (the last slot) is moved; with
 *     a value the payload follows the rule of its declared inner type (a
 *     destination without a value first gets the inner default, a new empty
 *     string for a string); without one the destination's payload is
 *     released and set to -1. So option<string> gets a string of its own;
 *   - wrap, interface and the other reference types (0x656f7c): the slots
 *     are moved, the new object retained and the old one released: shared,
 *     also as the payload of an option (option<wrap<string>>).
 * This VM copies the whole page instead (copy_page). Before the change, the
 * payload of an option or wrap member went to vm_copy as a page whatever it
 * held: a string slot there has no page (heap_get_page gives NULL without a
 * warning), and vm_copy_page(NULL) made a page slot without a page. It reads
 * as an empty string, and system.SerializeStruct refuses it ("invalid string
 * handle", nothing written). A generic array (elements AIN_STRUCT to
 * copy_page) holding strings went the same way.
 *
 * Port strategy the expectations allow for: the page copy stays (the member
 * by member assignment in place is a later change), so a destination's
 * string is a new slot with the same text, not the old slot rewritten; an
 * option<struct> payload is still deep-copied as before (not written into
 * the destination's own object; that is the later change too), and a
 * wrap<struct> or interface payload is shared and retained once more, as the
 * original does (struct-assign-share covers that rule). For a
 * member declared option<string> or a wrap of a string, by the slot the
 * payload holds: a live string is copied (option<string>) or shared and
 * retained (through a wrap); for option<string> a page slot without a page
 * (written by an earlier build, read back from an image) and a handle that
 * is not live give a new empty string (what they read as); anything else
 * goes to vm_copy as before the change (through a wrap: a handle that is not
 * live moved as it is, a page slot copied as a page; for option<string>: a
 * live slot of another kind, such as a real page). The original has no such
 * slots to follow. With no declaration (vm_copy called with a page type for
 * a slot that holds a string) the text is copied into a new string. Before
 * v14 nothing changes. A page slot without a page as such stays legal (an
 * empty array, an option's initial value).
 *
 * Cases (each in its own fork; "before" = with the engine files of the
 * parent):
 *   SA1  The smallest failing case: DungeonMusicInfo (option<string>, void,
 *        bool) with a value, assigned over one without: the destination's
 *        payload is a live string of its own with the same text, flag 0,
 *        bool moved; the source's string keeps its slot and its reference
 *        count; no new page slot without a page; nothing left after both
 *        objects go. Fails before (a page slot without a page).
 *   SA2  vm_copy(string, AIN_OPTION) and (string, AIN_WRAP): a new string
 *        slot with the same text; the source's count unchanged. Fail before.
 *   SA3  vm_copy(string, t) for AIN_IFACE, AIN_IFACE_WRAP, AIN_STRUCT,
 *        AIN_DELEGATE, AIN_ARRAY_INT (a typed array) and AIN_ARRAY: the
 *        same. Fail before.
 *   SA4  option<string> without a value over one without, and over one with
 *        a value: (-1, 1) moved, the destination's old string released
 *        once (a second holder keeps it alive with one reference).
 *   SA5  option<string> with a value over one with another value: the new
 *        text; the old string released once. Fails before.
 *   SA6  option<int> with a value equal to a live string's slot number, and
 *        without: the number is moved as a number; that string's count is
 *        unchanged and no slot is made (counted against an assignment of
 *        the same struct without the value).
 *   SA7  option of another value type (enum, float, bool, long int; this
 *        AIN has enum ones): SA6's checks on one of them.
 *   SA8  option<struct> with an object: deep-copied as before (a new object
 *        of the same struct; the source object's count unchanged).
 *   SA9  wrap<struct> (not member 0): the object shared and retained once
 *        more (deep-copied before struct-assign-share's change).
 *   SA10 interface: the object shared and retained once more, the second
 *        slot moved (deep-copied before struct-assign-share's change).
 *   SA11 A plain string member: a new string slot with the same text, as
 *        before.
 *   SA12 The destination's payload is a page slot without a page held by
 *        two (as an image written by an earlier build can have it): it is
 *        released once (the other holder's reference stays), the
 *        destination gets the string. Fails before.
 *   SA13 The source is the destination: the object keeps its page (checked
 *        first), nothing changes, no slot is made.
 *   SA14 The source's payload is a page slot without a page: the
 *        destination gets an empty string, no new page slot without a page;
 *        the source's slot keeps its count.
 *   SA15 Nested: OpenMapInfo (string, DungeonMusicInfo) whose member object
 *        has a value: the destination's member object is a new object whose
 *        payload is a string of its own. Fails before.
 *   SA16 A generic array (AIN_ARRAY, rank 1) of two strings, copied
 *        (vm_copy_page): each element a new string slot with the same
 *        text. Fails before.
 *   SA17 500 assignments, a value and none in turn, then three more: the
 *        live slot count does not grow, the last payload is a string, no
 *        page slot without a page is left; the source's string keeps one
 *        reference. Fails before (the payload).
 *   SA18 SpecialCustomerEventResult (option<string>, void,
 *        array<RequestMatching>, int) with a value: the payload is a string
 *        of its own, the int moved. Fails before.
 *   SA19 wrap<string> and option<wrap<string>> members, where the AIN has
 *        them: the same string slot, retained once more, given back when the
 *        destination goes. (wrap<string> fails before: deep copy.)
 *   SA20 The version guard: with ain->version 13, vm_copy(string,
 *        AIN_OPTION / AIN_STRUCT) gives a page slot, as before the change.
 *   SA21 option<string> whose payload is a handle above 0 that is not live
 *        (a string slot released, with more released after it so the next
 *        allocations do not take it): the destination gets a new empty
 *        string of its own; the released slot stays released. Fails before
 *        (the handle moved as it is).
 *   SA22 wrap<string> whose payload is such a handle: moved as it is, not
 *        retained (the slot stays released), no slot made.
 *   SA23 option<string> whose payload is a real page (a mismatched
 *        declaration): deep-copied as before the change (a new object of
 *        the same struct; the source object's count unchanged).
 *   SA24 Two objects share one wrap<string> payload (two references) and
 *        one is assigned to the other: released once and retained once, the
 *        same slot with two references; one each after either goes. Fails
 *        before (deep copy).
 *   SA25 The version guard of the page copy: with ain->version 13,
 *        heap_struct_assign of a DungeonMusicInfo with a value gives a page
 *        slot without a page, as before the change.
 *   SA26 wrap<string> whose payload is a page slot without a page: vm_copy
 *        as before the change (another page slot without a page; the
 *        source's slot not retained).
 *   SA27 option<string> whose payload is a handle beyond the heap (1 << 30,
 *        far past heap_size; the case only compares it as a number and never
 *        indexes the heap with it): the destination gets a new empty string
 *        of its own, flag 0, bool 1; one slot made. Fails before (the handle
 *        moved as it is).
 *   SA28 wrap<string> whose payload is such a handle: moved as it is and not
 *        retained (a handle beyond the heap has no count to check; heap_ref
 *        and heap_unref leave it alone), no slot made.
 *   SA29 wrap<string> whose payload is a real page (a mismatched
 *        declaration): deep-copied as before the change (a new object of the
 *        same struct; the source object's count unchanged).
 *   SB1 Real bytecode: DungeonMusicInfo's constructor (musicId with a
 *        value, PlayContinuously 1) and LocalGame's DungeonMusicInfo setter
 *        (SR_ASSIGN into a member that holds an object); the member keeps
 *        its object, whose payload is a live string with the text; the
 *        object is written by ss_serialize_file and read back into a new
 *        one with the same text, flag and bool. Fails before: the writer
 *        refuses the payload; the case prints the writer's message.
 *   SB2  The setter into a member that is -1 (SR_ASSIGN's uninitialized
 *        branch), then the MusicId getter: it returns the text. Fails before.
 *   SB3  The engine image written after SB1 (rsm) has the payload as a
 *        string. Fails before.
 *   SB4  An image holding the bad payload (made here as an earlier build
 *        wrote it) read back: the payload is still a page slot without a
 *        page and the save still refuses it (no repair when reading, as
 *        decided); the setter with no music makes it writable, and the
 *        setter with music then gives a writable string. The last step
 *        fails before.
 *   SB5  The same with an engine image named by XS4_SAS_IMAGE (it is
 *        copied into the case's folder and read from there): LocalGame's
 *        member, the save of the member and of LocalGame. Without the
 *        variable the case is not in the case list: the mode's first line
 *        says so, and its last line counts the cases that ran.
 * Save files and images go to a mkdtemp folder (save_persist's
 * sp_setup_dir), removed at the end of each case.
 */
#include <fcntl.h>
#include <limits.h>

#define SAS_TEXT "sas-music-01"
#define SAS_TEXT2 "sas-music-02"

static int sas_struct(const char *name)
{
	int s = ain_get_struct(ain, (char *)name);
	if (s < 0)
		xc_env_fail("a struct the case needs is not in this AIN");
	return s;
}

static int sas_fn_args(const char *name, int nr_args)
{
	for (int i = 0; i < ain->nr_functions; i++)
		if (!strcmp(ain->functions[i].name, name) && ain->functions[i].nr_args == nr_args)
			return i;
	xc_env_fail("a function the case needs is not in this AIN");
	return -1;
}

static int sas_str(const char *text)
{
	return heap_alloc_string(make_string(text, strlen(text)));
}

static bool sas_is_str(int slot, const char *text)
{
	return string_index_valid(slot) && heap[slot].s && !strcmp(heap[slot].s->text, text);
}

static union vm_value *sas_v(int obj)
{
	return heap[obj].page->values;
}

/* Page slots without a page (also what an empty array is; the cases compare
 * counts before and after). */
static int sas_pageless(void)
{
	int n = 0;
	for (size_t i = 2; i < heap_size; i++)
		if (HEAP_REF(i) > 0 && heap[i].type == VM_PAGE && !heap[i].page)
			n++;
	return n;
}

static int sas_pageless_slot(int refs)
{
	int x = heap_alloc_slot(VM_PAGE);
	heap_set_page(x, NULL);
	for (int i = 1; i < refs; i++)
		heap_ref(x);
	return x;
}

static const char *sas_desc(int slot)
{
	static char buf[4][160];
	static int k;
	char *b = buf[k++ & 3];
	if (slot <= 0 || (size_t)slot >= heap_size)
		snprintf(b, 160, "%d", slot);
	else if (heap[slot].type == VM_STRING)
		snprintf(b, 160, "%d (string \"%s\", ref %d)", slot, heap[slot].s ? heap[slot].s->text : "(null)",
			 HEAP_REF(slot));
	else if (heap[slot].type == VM_PAGE)
		snprintf(b, 160, "%d (page %s, ref %d)", slot, heap[slot].page ? "present" : "NONE", HEAP_REF(slot));
	else
		snprintf(b, 160, "%d (type %d, ref %d)", slot, heap[slot].type, HEAP_REF(slot));
	return b;
}

/* A DungeonMusicInfo object; text NULL: no value. */
static int sas_dmi(const char *text, int play)
{
	int s = sas_struct("DungeonMusicInfo");
	XC_CHECK(ain->structures[s].nr_members == 3 && ain->structures[s].members[0].type.data == AIN_OPTION
		 && ain->structures[s].members[0].type.array_type
		 && ain->structures[s].members[0].type.array_type->data == AIN_STRING
		 && ain->structures[s].members[1].type.data == AIN_VOID
		 && ain->structures[s].members[2].type.data == AIN_BOOL
		 && ain->structures[s].destructor <= 0,
		 "DungeonMusicInfo is not the struct this case was written for");
	int o = alloc_struct(s);
	union vm_value *v = sas_v(o);
	XC_CHECK(v[0].i == -1 && v[1].i == 1, "a new DungeonMusicInfo is (%d, %d), want none (-1, 1)", v[0].i, v[1].i);
	if (text) {
		v[0].i = sas_str(text);
		v[1].i = 0;
	}
	v[2].i = play;
	return o;
}

/* --- SA1 ------------------------------------------------------------------ */
static void sas1(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int pl0 = sas_pageless();
	int src = sas_dmi(SAS_TEXT, 1), dst = sas_dmi(NULL, 0);
	int s = sas_v(src)[0].i, sref = HEAP_REF(s);
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA1 destination (%s, %d, %d); source payload %s; page slots without a page %d -> %d\n",
	       sas_desc(d[0].i), d[1].i, d[2].i, sas_desc(s), pl0, sas_pageless());
	XC_CHECK(sas_is_str(d[0].i, SAS_TEXT), "SA1 the destination's payload is %s, want a string \"%s\"", sas_desc(d[0].i),
		 SAS_TEXT);
	XC_CHECK(d[0].i != s, "SA1 the destination shares the source's string slot (option<string> is not shared)");
	XC_CHECK(d[1].i == 0 && d[2].i == 1, "SA1 flag %d bool %d, want 0 1", d[1].i, d[2].i);
	XC_CHECK(sas_v(src)[0].i == s && sas_is_str(s, SAS_TEXT) && HEAP_REF(s) == sref,
		 "SA1 the source's string changed: %s (ref was %d)", sas_desc(s), sref);
	XC_CHECK(sas_pageless() == pl0, "SA1 %d new page slot(s) without a page", sas_pageless() - pl0);
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA1 %zu slot(s) left after both objects went", live_slots() - live0);
}

/* --- SA2 / SA3 ------------------------------------------------------------ */
static void sas_vm_copy_types(const char *id, const enum ain_data_type *types, int n)
{
	xc_ready();
	int pl0 = sas_pageless();
	for (int k = 0; k < n; k++) {
		size_t live0 = live_slots();
		int s = sas_str(SAS_TEXT);
		int r = vm_copy((union vm_value){ .i = s }, types[k]).i;
		printf("  %s vm_copy(string, %d) -> %s\n", id, types[k], sas_desc(r));
		XC_CHECK(r != s && sas_is_str(r, SAS_TEXT), "%s vm_copy(string, %d) gave %s, want a new string \"%s\"", id,
			 types[k], sas_desc(r), SAS_TEXT);
		XC_CHECK(HEAP_REF(s) == 1, "%s vm_copy(string, %d): the source's count is %d, want 1", id, types[k],
			 HEAP_REF(s));
		if (r > 0 && r != s && heap_index_valid(r))
			heap_unref(r);
		heap_unref(s);
		XC_CHECK(live_slots() == live0, "%s vm_copy(string, %d): %zu slot(s) left", id, types[k],
			 live_slots() - live0);
	}
	XC_CHECK(sas_pageless() == pl0, "%s %d page slot(s) without a page left", id, sas_pageless() - pl0);
}

static void sas2(void)
{
	static const enum ain_data_type t[] = { AIN_OPTION, AIN_WRAP };
	sas_vm_copy_types("SA2", t, 2);
}

static void sas3(void)
{
	static const enum ain_data_type t[] = { AIN_IFACE, AIN_IFACE_WRAP, AIN_STRUCT, AIN_DELEGATE, AIN_ARRAY_INT,
						AIN_ARRAY };
	sas_vm_copy_types("SA3", t, 6);
}

/* --- SA4 / SA5 ------------------------------------------------------------ */
static void sas4(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int pl0 = sas_pageless();
	int src = sas_dmi(NULL, 0), dst = sas_dmi(NULL, 1);
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	XC_CHECK(d[0].i == -1 && d[1].i == 1 && d[2].i == 0, "SA4 none over none gave (%d, %d, %d), want (-1, 1, 0)", d[0].i,
		 d[1].i, d[2].i);
	XC_CHECK(live_slots() == live1, "SA4 none over none made %zd slot(s)", (ssize_t)(live_slots() - live1));
	int dst2 = sas_dmi(SAS_TEXT2, 1);
	int old = sas_v(dst2)[0].i;
	heap_ref(old); /* a second holder */
	heap_struct_assign(dst2, src);
	d = sas_v(dst2);
	printf("  SA4 none over a value: (%s, %d, %d); old string %s\n", sas_desc(d[0].i), d[1].i, d[2].i, sas_desc(old));
	XC_CHECK(d[0].i == -1 && d[1].i == 1 && d[2].i == 0, "SA4 none over a value gave (%d, %d, %d), want (-1, 1, 0)",
		 d[0].i, d[1].i, d[2].i);
	XC_CHECK(sas_is_str(old, SAS_TEXT2) && HEAP_REF(old) == 1, "SA4 the old string is %s, want released once (ref 1)",
		 sas_desc(old));
	heap_unref(old);
	heap_unref(dst2);
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(sas_pageless() == pl0, "SA4 %d page slot(s) without a page", sas_pageless() - pl0);
	XC_CHECK(live_slots() == live0, "SA4 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

static void sas5(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int pl0 = sas_pageless();
	int src = sas_dmi(SAS_TEXT, 1), dst = sas_dmi(SAS_TEXT2, 0);
	int old = sas_v(dst)[0].i;
	heap_ref(old);
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA5 a value over a value: (%s, %d, %d); old string %s\n", sas_desc(d[0].i), d[1].i, d[2].i, sas_desc(old));
	XC_CHECK(sas_is_str(d[0].i, SAS_TEXT) && d[0].i != sas_v(src)[0].i && d[1].i == 0 && d[2].i == 1,
		 "SA5 the destination is (%s, %d, %d), want its own \"%s\", 0, 1", sas_desc(d[0].i), d[1].i, d[2].i, SAS_TEXT);
	XC_CHECK(sas_is_str(old, SAS_TEXT2) && HEAP_REF(old) == 1, "SA5 the old string is %s, want released once (ref 1)",
		 sas_desc(old));
	heap_unref(old);
	XC_CHECK(sas_pageless() == pl0, "SA5 %d new page slot(s) without a page", sas_pageless() - pl0);
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA5 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

/* --- member search for SA6..SA11, SA19 ------------------------------------ */
typedef bool (*sas_pred)(const struct ain_type *t);

static bool sas_struct_plain(int s, int skip)
{
	struct ain_struct *as = &ain->structures[s];
	if (as->destructor > 0 || as->nr_members <= 0)
		return false;
	for (int i = 0; i < as->nr_members; i++) {
		if (i == skip)
			continue;
		switch (as->members[i].type.data) {
		case AIN_STRUCT: case AIN_WRAP: case AIN_IFACE: case AIN_IFACE_WRAP: case AIN_OPTION:
		case AIN_DELEGATE: case AIN_ARRAY_TYPE: case AIN_ARRAY: case AIN_REF_TYPE: case AIN_UNKNOWN_TYPE_87:
			return false;
		default:
			break;
		}
	}
	return true;
}

/* No destructor and no other member that holds an object (strings, options,
 * delegates and arrays allowed: the cases using this compare slot counts
 * against an assignment of the same shape, not against zero). */
static bool sas_struct_loose(int s, int skip)
{
	struct ain_struct *as = &ain->structures[s];
	if (as->destructor > 0 || as->nr_members <= 0)
		return false;
	for (int i = 0; i < as->nr_members; i++) {
		if (i == skip)
			continue;
		switch (as->members[i].type.data) {
		case AIN_STRUCT: case AIN_WRAP: case AIN_IFACE: case AIN_IFACE_WRAP: case AIN_REF_TYPE:
		case AIN_UNKNOWN_TYPE_87:
			return false;
		default:
			break;
		}
	}
	return true;
}

/* The struct with the fewest members (no destructor, no other member that
 * holds an object; with loose, see sas_struct_loose) that has a member the
 * predicate takes; false if none. */
static bool sas_find_in(sas_pred pred, bool loose, int *sno, int *mno)
{
	int best = -1, bm = -1;
	for (int s = 0; s < ain->nr_structures; s++) {
		struct ain_struct *as = &ain->structures[s];
		for (int m = 0; m < as->nr_members; m++) {
			if (!pred(&as->members[m].type) || !(loose ? sas_struct_loose(s, m) : sas_struct_plain(s, m)))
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

static bool sas_find(sas_pred pred, int *sno, int *mno) { return sas_find_in(pred, false, sno, mno); }

static const struct ain_type *sas_inner(const struct ain_type *t) { return t ? t->array_type : NULL; }
static bool sas_p_opt_int(const struct ain_type *t)
{
	return t->data == AIN_OPTION && sas_inner(t) && sas_inner(t)->data == AIN_INT;
}
static bool sas_plain_struct_no(int no) { return no >= 0 && no < ain->nr_structures && sas_struct_plain(no, -1); }
static bool sas_p_opt_struct(const struct ain_type *t)
{
	return t->data == AIN_OPTION && sas_inner(t) && sas_inner(t)->data == AIN_STRUCT
		&& sas_plain_struct_no(sas_inner(t)->struc);
}
static bool sas_p_wrap_struct(const struct ain_type *t)
{
	return t->data == AIN_WRAP && sas_inner(t) && sas_inner(t)->data == AIN_STRUCT && sas_plain_struct_no(t->struc);
}
static bool sas_p_iface(const struct ain_type *t) { return t->data == AIN_IFACE; }
static bool sas_p_string(const struct ain_type *t) { return t->data == AIN_STRING; }
static bool sas_p_wrap_string(const struct ain_type *t)
{
	return t->data == AIN_WRAP && sas_inner(t) && sas_inner(t)->data == AIN_STRING;
}
static bool sas_p_opt_wrap_string(const struct ain_type *t)
{
	return t->data == AIN_OPTION && sas_inner(t) && sas_inner(t)->data == AIN_WRAP && sas_inner(sas_inner(t))
		&& sas_inner(sas_inner(t))->data == AIN_STRING;
}

static void sas_value_option_in(const char *id, int sno, int m)
{
	int pl0 = sas_pageless();
	int s = sas_str(SAS_TEXT);
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	/* An assignment of the same shape first: the other members' copies are
	 * then counted in live1. */
	heap_struct_assign(dst, src);
	size_t live1 = live_slots();
	sas_v(src)[m].i = s; /* a number that is also a live string's slot */
	sas_v(src)[m + 1].i = 0;
	heap_struct_assign(dst, src);
	printf("  %s %s.%s: (%d, %d) with a value\n", id, ain->structures[sno].name, ain->structures[sno].members[m].name,
	       sas_v(dst)[m].i, sas_v(dst)[m + 1].i);
	XC_CHECK(sas_v(dst)[m].i == s && sas_v(dst)[m + 1].i == 0, "%s the value is (%d, %d), want (%d, 0)", id,
		 sas_v(dst)[m].i, sas_v(dst)[m + 1].i, s);
	XC_CHECK(HEAP_REF(s) == 1 && live_slots() == live1, "%s the number was taken for a slot: string %s, %zd slot(s) made",
		 id, sas_desc(s), (ssize_t)(live_slots() - live1));
	sas_v(src)[m].i = -1;
	sas_v(src)[m + 1].i = 1;
	heap_struct_assign(dst, src);
	XC_CHECK(sas_v(dst)[m].i == -1 && sas_v(dst)[m + 1].i == 1, "%s none gave (%d, %d)", id, sas_v(dst)[m].i,
		 sas_v(dst)[m + 1].i);
	XC_CHECK(HEAP_REF(s) == 1 && live_slots() == live1 && sas_pageless() == pl0,
		 "%s string %s, %zd slot(s) made, %d page slot(s) without a page", id, sas_desc(s),
		 (ssize_t)(live_slots() - live1), sas_pageless() - pl0);
}

static void sas6(void)
{
	int sno, m;
	if (!sas_find_in(sas_p_opt_int, true, &sno, &m))
		xc_env_fail("no struct with an option<int> member of the shape the case needs");
	xc_ready();
	sas_value_option_in("SA6", sno, m);
}

/* option of another value type than int (an enum here); with none of a
 * usable shape the case only checks that there is none at all. */
static bool sas_p_opt_other_value(const struct ain_type *t)
{
	return t->data == AIN_OPTION && sas_inner(t) && sas_inner(t)->data != AIN_INT && ain_option_type_is_value(t);
}

static void sas7(void)
{
	xc_ready();
	int n = 0;
	for (int s = 0; s < ain->nr_structures; s++)
		for (int m = 0; m < ain->structures[s].nr_members; m++)
			n += sas_p_opt_other_value(&ain->structures[s].members[m].type);
	int sno, m;
	bool found = sas_find_in(sas_p_opt_other_value, true, &sno, &m);
	printf("  SA7 option members of another value type than int: %d%s\n", n, found ? "" : " (none of a usable shape)");
	if (found)
		sas_value_option_in("SA7", sno, m);
	else
		XC_CHECK(n == 0, "SA7 %d option member(s) of another value type, none of a shape the case can use", n);
}

/* An object deep-copied as before: a new live object of the same struct;
 * with shared, the same object retained once more. */
static void sas_object_member(const char *id, sas_pred pred, int extra_slot, bool shared)
{
	int sno, m;
	if (!sas_find(pred, &sno, &m))
		xc_env_fail("no struct of the shape the case needs");
	const struct ain_type *t = &ain->structures[sno].members[m].type;
	int inner = t->data == AIN_OPTION ? sas_inner(t)->struc : t->struc;
	if (inner < 0 || inner >= ain->nr_structures || ain->structures[inner].destructor > 0)
		xc_env_fail("the member's struct is not known or has a destructor");
	xc_ready();
	int pl0 = sas_pageless();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int obj = alloc_struct(inner);
	int old = sas_v(src)[m].i;
	if (old > 0)
		heap_unref(old);
	sas_v(src)[m].i = obj;
	if (extra_slot)
		sas_v(src)[m + 1].i = t->data == AIN_OPTION ? 0 : 7;
	int oref = HEAP_REF(obj);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  %s %s.%s: object %s -> %s\n", id, ain->structures[sno].name, ain->structures[sno].members[m].name,
	       sas_desc(obj), sas_desc(r));
	if (shared)
		XC_CHECK(r == obj && HEAP_REF(obj) == oref + 1, "%s the member is %s, want the same object retained once more "
			 "(ref %d)", id, sas_desc(r), oref + 1);
	else
		XC_CHECK(r != obj && page_index_valid(r) && heap[r].page && heap[r].page->type == STRUCT_PAGE
			 && heap[r].page->index == inner, "%s the member is %s, want a new object of struct %d (deep copy, as "
			 "before)", id, sas_desc(r), inner);
	if (!shared)
		XC_CHECK(HEAP_REF(obj) == oref, "%s the source object's count %d, was %d", id, HEAP_REF(obj), oref);
	if (extra_slot)
		XC_CHECK(sas_v(dst)[m + 1].i == sas_v(src)[m + 1].i, "%s the second slot %d, want %d", id, sas_v(dst)[m + 1].i,
			 sas_v(src)[m + 1].i);
	XC_CHECK(sas_pageless() == pl0, "%s %d page slot(s) without a page", id, sas_pageless() - pl0);
}

static void sas8(void) { sas_object_member("SA8", sas_p_opt_struct, 1, false); }
static void sas9(void) { sas_object_member("SA9", sas_p_wrap_struct, 0, true); }

static void sas10(void)
{
	int sno, m;
	if (!sas_find(sas_p_iface, &sno, &m))
		xc_env_fail("no struct with an interface member of the shape the case needs");
	int inner = ri_plain_struct();
	xc_ready();
	int pl0 = sas_pageless();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int obj = alloc_struct(inner);
	sas_v(src)[m].i = obj;
	sas_v(src)[m + 1].i = 3;
	int oref = HEAP_REF(obj);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA10 %s.%s: object %s -> %s, offset %d\n", ain->structures[sno].name, ain->structures[sno].members[m].name,
	       sas_desc(obj), sas_desc(r), sas_v(dst)[m + 1].i);
	XC_CHECK(r == obj, "SA10 the member is %s, want the same object (shared)", sas_desc(r));
	XC_CHECK(sas_v(dst)[m + 1].i == 3 && HEAP_REF(obj) == oref + 1, "SA10 offset %d, object count %d (was %d, want +1)",
		 sas_v(dst)[m + 1].i, HEAP_REF(obj), oref);
	XC_CHECK(sas_pageless() == pl0, "SA10 %d page slot(s) without a page", sas_pageless() - pl0);
}

static void sas11(void)
{
	int sno, m;
	if (!sas_find(sas_p_string, &sno, &m))
		xc_env_fail("no struct with a string member of the shape the case needs");
	xc_ready();
	size_t live0 = live_slots();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int s = sas_str(SAS_TEXT);
	if (sas_v(src)[m].i > 0)
		heap_unref(sas_v(src)[m].i);
	sas_v(src)[m].i = s;
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA11 %s.%s: %s -> %s\n", ain->structures[sno].name, ain->structures[sno].members[m].name, sas_desc(s),
	       sas_desc(r));
	XC_CHECK(r != s && sas_is_str(r, SAS_TEXT) && HEAP_REF(s) == 1, "SA11 the member is %s (source %s)", sas_desc(r),
		 sas_desc(s));
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA11 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

/* --- SA12..SA14 ----------------------------------------------------------- */
static void sas12(void)
{
	xc_ready();
	int src = sas_dmi(SAS_TEXT, 1), dst = sas_dmi(NULL, 0);
	int x = sas_pageless_slot(2);
	sas_v(dst)[0].i = x;
	sas_v(dst)[1].i = 0;
	int pl0 = sas_pageless();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA12 over a payload without a page: (%s, %d, %d); old %s\n", sas_desc(d[0].i), d[1].i, d[2].i, sas_desc(x));
	XC_CHECK(sas_is_str(d[0].i, SAS_TEXT) && d[1].i == 0 && d[2].i == 1, "SA12 the destination is (%s, %d, %d)",
		 sas_desc(d[0].i), d[1].i, d[2].i);
	XC_CHECK(heap_index_valid(x) && heap[x].type == VM_PAGE && HEAP_REF(x) == 1,
		 "SA12 the old slot is %s, want released once (ref 1)", sas_desc(x));
	XC_CHECK(sas_pageless() == pl0, "SA12 %d page slot(s) without a page more", sas_pageless() - pl0);
	heap_unref(x);
	XC_CHECK(!heap_index_valid(x), "SA12 the old slot is still live after its last holder went");
}

static void sas13(void)
{
	xc_ready();
	int o = sas_dmi(SAS_TEXT, 1);
	int s = sas_v(o)[0].i;
	size_t live0 = live_slots();
	heap_struct_assign(o, o);
	XC_CHECK(page_index_valid(o) && heap[o].page && heap[o].page->nr_vars == 3,
		 "SA13 assigning an object to itself took its page: %s", sas_desc(o));
	if (!(page_index_valid(o) && heap[o].page && heap[o].page->nr_vars == 3))
		return;
	XC_CHECK(sas_v(o)[0].i == s && sas_is_str(s, SAS_TEXT) && HEAP_REF(s) == 1 && sas_v(o)[1].i == 0
		 && sas_v(o)[2].i == 1 && live_slots() == live0, "SA13 assigning an object to itself changed it: %s",
		 sas_desc(sas_v(o)[0].i));
}

static void sas14(void)
{
	xc_ready();
	int src = sas_dmi(NULL, 1), dst = sas_dmi(NULL, 0);
	int x = sas_pageless_slot(1);
	sas_v(src)[0].i = x;
	sas_v(src)[1].i = 0;
	int pl0 = sas_pageless();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA14 from a payload without a page: (%s, %d, %d)\n", sas_desc(d[0].i), d[1].i, d[2].i);
	XC_CHECK(sas_is_str(d[0].i, "") && d[1].i == 0 && d[2].i == 1, "SA14 the destination is (%s, %d, %d), want (\"\", 0, 1)",
		 sas_desc(d[0].i), d[1].i, d[2].i);
	XC_CHECK(sas_pageless() == pl0 && HEAP_REF(x) == 1, "SA14 %d page slot(s) without a page more; source slot %s",
		 sas_pageless() - pl0, sas_desc(x));
}

/* --- SA15 nested ---------------------------------------------------------- */
static void sas15(void)
{
	int omi = sas_struct("OpenMapInfo"), dmi = sas_struct("DungeonMusicInfo");
	struct ain_struct *as = &ain->structures[omi];
	int m = -1;
	for (int i = 0; i < as->nr_members; i++)
		if (as->members[i].type.data == AIN_STRUCT && as->members[i].type.struc == dmi)
			m = i;
	if (m < 0 || as->destructor > 0)
		xc_env_fail("OpenMapInfo is not the struct this case was written for");
	xc_ready();
	int pl0 = sas_pageless();
	size_t live0 = live_slots();
	int src = alloc_struct(omi), dst = alloc_struct(omi);
	int inner_src = sas_dmi(SAS_TEXT, 1);
	sas_v(src)[m].i = inner_src;
	sas_v(dst)[m].i = sas_dmi(NULL, 0);
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	XC_CHECK(r != inner_src && page_index_valid(r) && heap[r].page && heap[r].page->index == dmi,
		 "SA15 the member object is %s", sas_desc(r));
	if (page_index_valid(r) && heap[r].page && heap[r].page->nr_vars == 3) {
		union vm_value *d = sas_v(r);
		printf("  SA15 nested: (%s, %d, %d)\n", sas_desc(d[0].i), d[1].i, d[2].i);
		XC_CHECK(sas_is_str(d[0].i, SAS_TEXT) && d[0].i != sas_v(inner_src)[0].i && d[1].i == 0 && d[2].i == 1,
			 "SA15 the nested payload is (%s, %d, %d)", sas_desc(d[0].i), d[1].i, d[2].i);
	}
	XC_CHECK(sas_pageless() == pl0, "SA15 %d page slot(s) without a page", sas_pageless() - pl0);
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA15 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

/* --- SA16 generic array --------------------------------------------------- */
static void sas16(void)
{
	xc_ready();
	int pl0 = sas_pageless();
	size_t live0 = live_slots();
	struct page *p = alloc_page(ARRAY_PAGE, AIN_ARRAY, 2);
	p->array.rank = 1;
	p->array.struct_type = -1;
	p->array.elem_slots = 0;
	p->values[0].i = sas_str(SAS_TEXT);
	p->values[1].i = sas_str(SAS_TEXT2);
	int a = heap_alloc_page(p);
	int c = vm_copy_page(heap[a].page);
	struct page *q = heap[c].page;
	XC_CHECK(q && q->nr_vars == 2, "SA16 the copy has no page of two elements");
	if (q && q->nr_vars == 2) {
		printf("  SA16 copy: %s, %s\n", sas_desc(q->values[0].i), sas_desc(q->values[1].i));
		XC_CHECK(sas_is_str(q->values[0].i, SAS_TEXT) && q->values[0].i != p->values[0].i
			 && sas_is_str(q->values[1].i, SAS_TEXT2) && q->values[1].i != p->values[1].i,
			 "SA16 the elements are %s, %s, want new strings", sas_desc(q->values[0].i), sas_desc(q->values[1].i));
	}
	XC_CHECK(HEAP_REF(p->values[0].i) == 1 && HEAP_REF(p->values[1].i) == 1, "SA16 the source's strings changed counts");
	XC_CHECK(sas_pageless() == pl0, "SA16 %d page slot(s) without a page", sas_pageless() - pl0);
	heap_unref(c);
	heap_unref(a);
	XC_CHECK(live_slots() == live0, "SA16 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

/* --- SA17 long run -------------------------------------------------------- */
static void sas17(void)
{
	xc_ready();
	int pl0 = sas_pageless();
	int with = sas_dmi(SAS_TEXT, 1), none = sas_dmi(NULL, 0), dst = sas_dmi(NULL, 0);
	int s = sas_v(with)[0].i;
	size_t live_after2 = 0;
	for (int i = 0; i < 500; i++) {
		heap_struct_assign(dst, i % 2 ? none : with);
		if (i == 1)
			live_after2 = live_slots();
	}
	size_t live_none = live_slots();
	heap_struct_assign(dst, with);
	heap_struct_assign(dst, none);
	heap_struct_assign(dst, with);
	printf("  SA17 after 503 assignments: live %zu (after two %zu), payload %s, page slots without a page %d -> %d, "
	       "string %s\n", live_slots(), live_after2, sas_desc(sas_v(dst)[0].i), pl0, sas_pageless(), sas_desc(s));
	XC_CHECK(live_none == live_after2 && live_slots() == live_after2 + 1, "SA17 the live slots grew: %zu, %zu after two",
		 live_slots(), live_after2);
	XC_CHECK(sas_is_str(sas_v(dst)[0].i, SAS_TEXT), "SA17 the payload is %s after the last one", sas_desc(sas_v(dst)[0].i));
	XC_CHECK(sas_pageless() == pl0, "SA17 %d page slot(s) without a page", sas_pageless() - pl0);
	XC_CHECK(HEAP_REF(s) == 1, "SA17 the source's string has %d references, want 1", HEAP_REF(s));
}

/* --- SA18 the other struct ------------------------------------------------ */
static void sas18(void)
{
	int sno = sas_struct("SpecialCustomerEventResult");
	struct ain_struct *as = &ain->structures[sno];
	if (as->nr_members != 4 || as->members[0].type.data != AIN_OPTION || !as->members[0].type.array_type
	    || as->members[0].type.array_type->data != AIN_STRING || as->members[3].type.data != AIN_INT
	    || as->destructor > 0)
		xc_env_fail("SpecialCustomerEventResult is not the struct this case was written for");
	xc_ready();
	int pl0 = sas_pageless();
	int src = alloc_struct(sno), dst = alloc_struct(sno);
	int s = sas_str(SAS_TEXT);
	sas_v(src)[0].i = s;
	sas_v(src)[1].i = 0;
	sas_v(src)[3].i = 5;
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA18 (%s, %d, %s, %d)\n", sas_desc(d[0].i), d[1].i, sas_desc(d[2].i), d[3].i);
	XC_CHECK(sas_is_str(d[0].i, SAS_TEXT) && d[0].i != s && d[1].i == 0 && d[3].i == 5,
		 "SA18 the destination is (%s, %d, .., %d)", sas_desc(d[0].i), d[1].i, d[3].i);
	XC_CHECK(HEAP_REF(s) == 1 && sas_pageless() == pl0, "SA18 source string %s; %d page slot(s) without a page",
		 sas_desc(s), sas_pageless() - pl0);
}

/* --- SA19 wraps of a string ----------------------------------------------- */
static void sas19(void)
{
	xc_ready();
	int found = 0;
	sas_pred preds[2] = { sas_p_wrap_string, sas_p_opt_wrap_string };
	const char *what[2] = { "wrap<string>", "option<wrap<string>>" };
	for (int k = 0; k < 2; k++) {
		int sno, m;
		if (!sas_find_in(preds[k], true, &sno, &m)) {
			printf("  SA19 %s: no struct of the shape in this AIN, not checked\n", what[k]);
			continue;
		}
		found++;
		int pl0 = sas_pageless();
		size_t live0 = live_slots();
		int src = alloc_struct(sno), dst = alloc_struct(sno);
		heap_struct_assign(dst, src); /* the other members' copies, see sas_struct_loose */
		int s = sas_str(SAS_TEXT);
		if (sas_v(src)[m].i > 0)
			heap_unref(sas_v(src)[m].i);
		sas_v(src)[m].i = s;
		if (k == 1)
			sas_v(src)[m + 1].i = 0;
		heap_struct_assign(dst, src);
		int r = sas_v(dst)[m].i;
		printf("  SA19 %s %s.%s: %s -> %s\n", what[k], ain->structures[sno].name, ain->structures[sno].members[m].name,
		       sas_desc(s), sas_desc(r));
		XC_CHECK(r == s && HEAP_REF(s) == 2, "SA19 %s: the member is %s, want the same string retained once more",
			 what[k], sas_desc(r));
		if (k == 1)
			XC_CHECK(sas_v(dst)[m + 1].i == 0, "SA19 %s: flag %d", what[k], sas_v(dst)[m + 1].i);
		heap_unref(dst);
		XC_CHECK(HEAP_REF(s) == 1, "SA19 %s: the string has %d references after the destination went, want 1", what[k],
			 HEAP_REF(s));
		heap_unref(src);
		XC_CHECK(sas_pageless() == pl0 && live_slots() == live0, "SA19 %s: %d page slot(s) without a page, %zd slot(s) left",
			 what[k], sas_pageless() - pl0, (ssize_t)(live_slots() - live0));
	}
	XC_CHECK(found > 0, "SA19 the AIN has neither shape");
}

/* --- SA20 version guard --------------------------------------------------- */
static void sas20(void)
{
	xc_ready();
	int saved = ain->version;
	static const enum ain_data_type t[] = { AIN_OPTION, AIN_STRUCT };
	for (int k = 0; k < 2; k++) {
		int s = sas_str(SAS_TEXT);
		ain->version = 13;
		int r = vm_copy((union vm_value){ .i = s }, t[k]).i;
		ain->version = saved;
		printf("  SA20 version 13: vm_copy(string, %d) -> %s\n", t[k], sas_desc(r));
		XC_CHECK(r > 0 && (size_t)r < heap_size && heap[r].type == VM_PAGE && !heap[r].page,
			 "SA20 version 13: vm_copy(string, %d) gave %s, want a page slot as before the change", t[k], sas_desc(r));
	}
}

/* --- SA21..SA26 the payload's actual slot --------------------------------- */

/* A handle above 0 that is not live: a string slot made and released. 64
 * more slots are released after it, so the next allocations take those
 * first (the free list gives back the slot released last). */
static int sas_dead_handle(void)
{
	int pad[64];
	int n = sas_str(SAS_TEXT);
	for (int i = 0; i < 64; i++)
		pad[i] = sas_str("sas-pad");
	heap_unref(n);
	for (int i = 0; i < 64; i++)
		heap_unref(pad[i]);
	XC_CHECK(n > 1 && !heap_index_valid(n) && HEAP_REF(n) == 0, "the released slot %d is still live", n);
	return n;
}

/* The struct with a wrap<string> member SA19 uses; src and dst are new
 * objects of it, dst assigned from src once (the other members' copies). */
static int sas_wrap_string_pair(const char *id, int *src, int *dst)
{
	int sno, m;
	if (!sas_find_in(sas_p_wrap_string, true, &sno, &m))
		xc_env_fail("no struct with a wrap<string> member of the shape the case needs");
	*src = alloc_struct(sno);
	*dst = alloc_struct(sno);
	heap_struct_assign(*dst, *src);
	XC_CHECK(sas_v(*src)[m].i == -1 && sas_v(*dst)[m].i == -1, "%s a new %s.%s is (%d, %d), want -1", id,
		 ain->structures[sno].name, ain->structures[sno].members[m].name, sas_v(*src)[m].i, sas_v(*dst)[m].i);
	printf("  %s %s.%s\n", id, ain->structures[sno].name, ain->structures[sno].members[m].name);
	return m;
}

static void sas21(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int src = sas_dmi(NULL, 1), dst = sas_dmi(NULL, 0);
	int n = sas_dead_handle();
	sas_v(src)[0].i = n;
	sas_v(src)[1].i = 0;
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	printf("  SA21 from a handle that is not live (%s): (%s, %d, %d)\n", sas_desc(n), sas_desc(d[0].i), d[1].i, d[2].i);
	XC_CHECK(d[0].i != n && sas_is_str(d[0].i, "") && HEAP_REF(d[0].i) == 1 && d[1].i == 0 && d[2].i == 1,
		 "SA21 the destination is (%s, %d, %d), want a new empty string of its own, 0, 1", sas_desc(d[0].i), d[1].i,
		 d[2].i);
	XC_CHECK(!heap_index_valid(n) && HEAP_REF(n) == 0, "SA21 the slot that was not live is %s, want still released",
		 sas_desc(n));
	XC_CHECK(live_slots() == live1 + 1, "SA21 %zd slot(s) made, want 1 (the empty string)",
		 (ssize_t)(live_slots() - live1));
	sas_v(src)[0].i = -1;
	sas_v(src)[1].i = 1;
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA21 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

static void sas22(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int src, dst;
	int m = sas_wrap_string_pair("SA22", &src, &dst);
	int n = sas_dead_handle();
	sas_v(src)[m].i = n;
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA22 from a handle that is not live: %s -> %s\n", sas_desc(n), sas_desc(r));
	XC_CHECK(r == n, "SA22 the member is %s, want the handle moved as it is (%d)", sas_desc(r), n);
	XC_CHECK(!heap_index_valid(n) && HEAP_REF(n) == 0, "SA22 the slot that was not live is %s, want still released",
		 sas_desc(n));
	XC_CHECK(live_slots() == live1, "SA22 %zd slot(s) made", (ssize_t)(live_slots() - live1));
	sas_v(src)[m].i = -1;
	sas_v(dst)[m].i = -1;
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA22 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

static void sas23(void)
{
	int inner = ri_plain_struct();
	xc_ready();
	int src = sas_dmi(NULL, 1), dst = sas_dmi(NULL, 0);
	int obj = alloc_struct(inner);
	sas_v(src)[0].i = obj;
	sas_v(src)[1].i = 0;
	int oref = HEAP_REF(obj);
	int pl0 = sas_pageless();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	int r = d[0].i;
	printf("  SA23 option<string> holding a page: %s -> %s, %d, %d\n", sas_desc(obj), sas_desc(r), d[1].i, d[2].i);
	XC_CHECK(r != obj && page_index_valid(r) && heap[r].page && heap[r].page->type == STRUCT_PAGE
		 && heap[r].page->index == inner, "SA23 the payload is %s, want a new object of struct %d (deep copy, as "
		 "before the change)", sas_desc(r), inner);
	XC_CHECK(HEAP_REF(obj) == oref && d[1].i == 0 && d[2].i == 1, "SA23 source object count %d (was %d), flag %d, bool %d",
		 HEAP_REF(obj), oref, d[1].i, d[2].i);
	XC_CHECK(sas_pageless() == pl0, "SA23 %d page slot(s) without a page", sas_pageless() - pl0);
}

static void sas24(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int pl0 = sas_pageless();
	int src, dst;
	int m = sas_wrap_string_pair("SA24", &src, &dst);
	int s = sas_str(SAS_TEXT);
	sas_v(src)[m].i = s;
	heap_ref(s);
	sas_v(dst)[m].i = s; /* both hold it: two references */
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA24 one payload shared by both: %s -> %s\n", sas_desc(s), sas_desc(r));
	XC_CHECK(r == s && sas_is_str(s, SAS_TEXT) && HEAP_REF(s) == 2,
		 "SA24 the member is %s (string %s), want the same string with two references", sas_desc(r), sas_desc(s));
	XC_CHECK(live_slots() == live1, "SA24 %zd slot(s) made", (ssize_t)(live_slots() - live1));
	heap_unref(dst);
	XC_CHECK(sas_is_str(s, SAS_TEXT) && HEAP_REF(s) == 1, "SA24 after the destination went the string is %s, want ref 1",
		 sas_desc(s));
	heap_unref(src);
	XC_CHECK(live_slots() == live0 && sas_pageless() == pl0, "SA24 %zd slot(s) left, %d page slot(s) without a page",
		 (ssize_t)(live_slots() - live0), sas_pageless() - pl0);
}

static void sas25(void)
{
	xc_ready();
	int src = sas_dmi(SAS_TEXT, 1), dst = sas_dmi(NULL, 0);
	int s = sas_v(src)[0].i;
	int pl0 = sas_pageless();
	int saved = ain->version;
	ain->version = 13;
	heap_struct_assign(dst, src);
	ain->version = saved;
	int r = sas_v(dst)[0].i;
	printf("  SA25 version 13: heap_struct_assign -> (%s, %d, %d)\n", sas_desc(r), sas_v(dst)[1].i, sas_v(dst)[2].i);
	XC_CHECK(r > 0 && heap_index_valid(r) && heap[r].type == VM_PAGE && !heap[r].page && sas_pageless() == pl0 + 1,
		 "SA25 version 13: the payload is %s, want a page slot without a page as before the change", sas_desc(r));
	XC_CHECK(sas_is_str(s, SAS_TEXT) && HEAP_REF(s) == 1, "SA25 the source's string is %s", sas_desc(s));
}

static void sas26(void)
{
	xc_ready();
	int src, dst;
	int m = sas_wrap_string_pair("SA26", &src, &dst);
	int x = sas_pageless_slot(1);
	sas_v(src)[m].i = x;
	int pl0 = sas_pageless();
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA26 wrap<string> holding a page slot without a page: %s -> %s\n", sas_desc(x), sas_desc(r));
	XC_CHECK(r != x && r > 0 && heap_index_valid(r) && heap[r].type == VM_PAGE && !heap[r].page && HEAP_REF(r) == 1,
		 "SA26 the member is %s, want another page slot without a page (vm_copy, as before the change)", sas_desc(r));
	XC_CHECK(HEAP_REF(x) == 1 && sas_pageless() == pl0 + 1, "SA26 the source's slot %s, %d page slot(s) without a page more",
		 sas_desc(x), sas_pageless() - pl0);
}

/* --- SA27..SA29 ----------------------------------------------------------- */

/* A handle beyond the heap: 1 << 30, far past heap_size (an environment
 * failure if the heap were that large). The cases compare it as a number
 * only; they never index the heap with it. */
static int sas_far_handle(void)
{
	if (heap_size >= ((size_t)1 << 30))
		xc_env_fail("the heap reaches the handle the case uses");
	return 1 << 30;
}

static void sas27(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int src = sas_dmi(NULL, 1), dst = sas_dmi(NULL, 0);
	int n = sas_far_handle();
	sas_v(src)[0].i = n;
	sas_v(src)[1].i = 0;
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	union vm_value *d = sas_v(dst);
	int r = d[0].i;
	printf("  SA27 from a handle beyond the heap (%d, heap size %zu): (%s, %d, %d)\n", n, heap_size, sas_desc(r), d[1].i,
	       d[2].i);
	XC_CHECK(r != n && sas_is_str(r, "") && HEAP_REF(r) == 1 && d[1].i == 0 && d[2].i == 1,
		 "SA27 the destination is (%s, %d, %d), want a new empty string of its own, 0, 1", sas_desc(r), d[1].i, d[2].i);
	XC_CHECK(live_slots() == live1 + 1 && sas_v(src)[0].i == n && (size_t)n >= heap_size,
		 "SA27 %zd slot(s) made, want 1 (the empty string); source payload %d; heap size %zu",
		 (ssize_t)(live_slots() - live1), sas_v(src)[0].i, heap_size);
	sas_v(src)[0].i = -1;
	sas_v(src)[1].i = 1;
	if (d[0].i == n) {
		d[0].i = -1;
		d[1].i = 1;
	}
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA27 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

static void sas28(void)
{
	xc_ready();
	size_t live0 = live_slots();
	int src, dst;
	int m = sas_wrap_string_pair("SA28", &src, &dst);
	int n = sas_far_handle();
	sas_v(src)[m].i = n;
	size_t live1 = live_slots();
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA28 from a handle beyond the heap (heap size %zu): %d -> %s\n", heap_size, n, sas_desc(r));
	XC_CHECK(r == n, "SA28 the member is %s, want the handle moved as it is (%d)", sas_desc(r), n);
	XC_CHECK(live_slots() == live1 && (size_t)n >= heap_size, "SA28 %zd slot(s) made; heap size %zu",
		 (ssize_t)(live_slots() - live1), heap_size);
	sas_v(src)[m].i = -1;
	if (r == n)
		sas_v(dst)[m].i = -1;
	heap_unref(dst);
	heap_unref(src);
	XC_CHECK(live_slots() == live0, "SA28 %zd slot(s) left", (ssize_t)(live_slots() - live0));
}

static void sas29(void)
{
	int inner = ri_plain_struct();
	xc_ready();
	int src, dst;
	int m = sas_wrap_string_pair("SA29", &src, &dst);
	int obj = alloc_struct(inner);
	sas_v(src)[m].i = obj;
	int oref = HEAP_REF(obj);
	int pl0 = sas_pageless();
	heap_struct_assign(dst, src);
	int r = sas_v(dst)[m].i;
	printf("  SA29 wrap<string> holding a page: %s -> %s\n", sas_desc(obj), sas_desc(r));
	XC_CHECK(r != obj && page_index_valid(r) && heap[r].page && heap[r].page->type == STRUCT_PAGE
		 && heap[r].page->index == inner, "SA29 the member is %s, want a new object of struct %d (deep copy, as "
		 "before the change)", sas_desc(r), inner);
	XC_CHECK(HEAP_REF(obj) == oref, "SA29 the source object's count %d, was %d", HEAP_REF(obj), oref);
	XC_CHECK(sas_pageless() == pl0, "SA29 %d page slot(s) without a page", sas_pageless() - pl0);
}

/* --- SB: bytecode, save and image ----------------------------------------- */

/* Calls fno as a method of obj with int arguments; returns the first result
 * slot (or -999) and the second in *second. */
static int sas_call(int fno, int obj, int nargs, const int *args, int *second)
{
	int sp = stack_ptr, csp = call_stack_ptr;
	size_t ip = instr_ptr;
	stack_push(obj);
	for (int i = 0; i < nargs; i++)
		stack_push(args[i]);
	method_call(fno, VM_RETURN);
	vm_execute();
	instr_ptr = ip;
	XC_CHECK(call_stack_ptr == csp, "%s: call stack %d != %d", ain->functions[fno].name, call_stack_ptr, csp);
	int r = stack_ptr > sp ? stack[sp].i : -999;
	if (second)
		*second = stack_ptr > sp + 1 ? stack[sp + 1].i : -999;
	stack_ptr = sp;
	return r;
}

/* A DungeonMusicInfo made by its constructor (the overload with arguments). */
static int sas_dmi_constructed(const char *text, int play)
{
	int ctor = sas_fn_args("DungeonMusicInfo@0", 3);
	int o = sas_dmi(NULL, 0);
	int s = text ? sas_str(text) : -1;
	int args[3] = { s, text ? 0 : 1, play };
	sas_call(ctor, o, 3, args, NULL);
	if (s > 0)
		heap_unref(s);
	return o;
}

static int sas_localgame_member(int lg)
{
	int dmi = sas_struct("DungeonMusicInfo");
	int lgs = heap[lg].page->index;
	struct ain_struct *as = &ain->structures[lgs];
	int m = -1, n = 0;
	for (int i = 0; i < as->nr_members; i++)
		if (as->members[i].name && !strcmp(as->members[i].name, "<DungeonMusicInfo>")) {
			m = i;
			n++;
		}
	if (n != 1 || as->members[m].type.data != AIN_STRUCT || as->members[m].type.struc != dmi)
		xc_env_fail("LocalGame has no single <DungeonMusicInfo> member of that struct");
	return m;
}

static void sas_setter(int lg, int info)
{
	int set = sas_fn_args("LocalGame@DungeonMusicInfo::set", 1);
	int args[1] = { info };
	sas_call(set, lg, 1, args, NULL);
}

/* ss_serialize_file with the writer's messages caught (stderr); prints them. */
static bool sas_serialize(int root, const char *file, char *msg, size_t msgn)
{
	char path[PATH_MAX], log[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", sp_dir, file);
	snprintf(log, sizeof log, "%s/%s.stderr", sp_dir, file);
	fflush(stderr);
	int saved = dup(2);
	int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (saved < 0 || fd < 0)
		xc_env_fail("cannot catch the writer's messages");
	dup2(fd, 2);
	close(fd);
	bool ok = ss_serialize_file(path, "sas", &root, 1);
	fflush(stderr);
	dup2(saved, 2);
	close(saved);
	msg[0] = 0;
	FILE *fp = fopen(log, "rb");
	if (fp) {
		size_t n = fread(msg, 1, msgn - 1, fp);
		msg[n] = 0;
		fclose(fp);
	}
	unlink(log);
	printf("  serialize %s: %s%s%s", file, ok ? "written" : "REFUSED", msg[0] ? "; writer said: " : "\n", msg);
	return ok;
}

static bool sas_read_back(const char *file, int root)
{
	char path[PATH_MAX];
	snprintf(path, sizeof path, "%s/%s", sp_dir, file);
	return ss_deserialize_file(path, "sas", &root, 1);
}

static void sas_check_written(const char *id, int obj, const char *text, int play)
{
	static char msg[8192];
	bool ok = sas_serialize(obj, "sas.dat", msg, sizeof msg);
	XC_CHECK(ok, "%s the save refused the object", id);
	XC_CHECK(!strstr(msg, "invalid string handle"), "%s the writer reported an invalid string handle", id);
	if (!ok)
		return;
	int back = sas_dmi(NULL, 0);
	XC_CHECK(sas_read_back("sas.dat", back), "%s the save could not be read back", id);
	union vm_value *b = sas_v(back);
	XC_CHECK(text ? sas_is_str(b[0].i, text) && b[1].i == 0 : b[0].i == -1 && b[1].i == 1,
		 "%s read back (%s, %d), want %s", id, sas_desc(b[0].i), b[1].i, text ? text : "none");
	XC_CHECK(b[2].i == play, "%s read back bool %d, want %d", id, b[2].i, play);
	heap_unref(back);
}

static void sasb_setup(void)
{
	sp_setup_dir();
	config.save_format = SAVE_FORMAT_RSM;
}

static void sasb1(void)
{
	sasb_setup();
	int lgs = sas_struct("LocalGame");
	int lg = alloc_struct(lgs);
	int m = sas_localgame_member(lg);
	int d = sas_dmi(NULL, 0);
	sas_v(lg)[m].i = d;
	int info = sas_dmi_constructed(SAS_TEXT, 1);
	xc_ready();
	XC_CHECK(sas_is_str(sas_v(info)[0].i, SAS_TEXT) && sas_v(info)[1].i == 0 && sas_v(info)[2].i == 1,
		 "SB1 the constructor made (%s, %d, %d)", sas_desc(sas_v(info)[0].i), sas_v(info)[1].i, sas_v(info)[2].i);
	int pl0 = sas_pageless();
	sas_setter(lg, info);
	union vm_value *v = sas_v(d);
	printf("  SB1 after the setter: member %d is %d (was %d): (%s, %d, %d)\n", m, sas_v(lg)[m].i, d, sas_desc(v[0].i),
	       v[1].i, v[2].i);
	XC_CHECK(sas_v(lg)[m].i == d, "SB1 the member changed its object");
	XC_CHECK(sas_is_str(v[0].i, SAS_TEXT) && v[0].i != sas_v(info)[0].i && v[1].i == 0 && v[2].i == 1,
		 "SB1 the member is (%s, %d, %d), want its own \"%s\", 0, 1", sas_desc(v[0].i), v[1].i, v[2].i, SAS_TEXT);
	XC_CHECK(sas_pageless() == pl0, "SB1 %d page slot(s) without a page", sas_pageless() - pl0);
	sas_check_written("SB1", d, SAS_TEXT, 1);
	sp_remove_dir();
}

static void sasb2(void)
{
	sasb_setup();
	int lg = alloc_struct(sas_struct("LocalGame"));
	int m = sas_localgame_member(lg);
	XC_CHECK(sas_v(lg)[m].i == -1, "SB2 a new LocalGame's member is %d, want -1", sas_v(lg)[m].i);
	int info = sas_dmi_constructed(SAS_TEXT, 0);
	xc_ready();
	int pl0 = sas_pageless();
	sas_setter(lg, info);
	int d = sas_v(lg)[m].i;
	XC_CHECK(d > 0 && page_index_valid(d) && heap[d].page && heap[d].page->nr_vars == 3, "SB2 the member is %s", sas_desc(d));
	if (!(d > 0 && page_index_valid(d) && heap[d].page && heap[d].page->nr_vars == 3))
		return;
	int get = ain_get_function(ain, "DungeonMusicInfo@MusicId::get");
	if (get < 0)
		xc_env_fail("no MusicId getter");
	int flag = -999;
	int r = sas_call(get, d, 0, NULL, &flag);
	printf("  SB2 member (%s, %d, %d); getter (%s, %d)\n", sas_desc(sas_v(d)[0].i), sas_v(d)[1].i, sas_v(d)[2].i,
	       sas_desc(r), flag);
	XC_CHECK(sas_is_str(sas_v(d)[0].i, SAS_TEXT), "SB2 the member's payload is %s", sas_desc(sas_v(d)[0].i));
	XC_CHECK(sas_is_str(r, SAS_TEXT) && flag == 0, "SB2 the getter returned (%s, %d), want (\"%s\", 0)", sas_desc(r), flag,
		 SAS_TEXT);
	if (r > 0 && heap_index_valid(r))
		heap_unref(r);
	XC_CHECK(sas_pageless() == pl0, "SB2 %d page slot(s) without a page", sas_pageless() - pl0);
	sas_check_written("SB2", d, SAS_TEXT, 0);
	sp_remove_dir();
}

static void sasb3(void)
{
	sasb_setup();
	int lg = alloc_struct(sas_struct("LocalGame"));
	int m = sas_localgame_member(lg);
	int d = sas_dmi(NULL, 0);
	sas_v(lg)[m].i = d;
	int info = sas_dmi_constructed(SAS_TEXT, 1);
	xc_ready();
	sas_setter(lg, info);
	int p = sas_v(d)[0].i;
	XC_CHECK(ri_save("sb3.dat"), "SB3 the image was not written");
	struct rsave *rs = ri_read_rsave("sb3.dat");
	XC_CHECK(rs != NULL, "SB3 the image cannot be read");
	if (rs) {
		int tag = p > 0 && p < rs->nr_heap_objs ? *(enum rsave_heap_tag *)rs->heap[p] : -99;
		printf("  SB3 image entry %d: tag %d (string %d)\n", p, tag, RSAVE_STRING);
		XC_CHECK(tag == RSAVE_STRING, "SB3 the payload %d is written with tag %d, want a string (%d)", p, tag, RSAVE_STRING);
		rsave_free(rs);
	}
	sp_remove_dir();
}

static void sasb4(void)
{
	static char msg[8192];
	sasb_setup();
	int lg = alloc_struct(sas_struct("LocalGame"));
	int m = sas_localgame_member(lg);
	int d = sas_dmi(NULL, 1);
	sas_v(lg)[m].i = d;
	int x = sas_pageless_slot(2);
	sas_v(d)[0].i = x;
	sas_v(d)[1].i = 0;
	heap_ref(lg); /* held by the test across the image */
	stack_push(lg); /* the load keeps what the stack leads to */
	xc_ready();
	XC_CHECK(ri_save("sb4.dat"), "SB4 the image was not written");
	XC_CHECK(vm_load_image(RI_KEY, "sb4.dat"), "SB4 the image was not read back");
	XC_CHECK(page_index_valid(lg) && heap[lg].page && sas_v(lg)[m].i == d, "SB4 LocalGame did not come back");
	XC_CHECK(heap[x].type == VM_PAGE && !heap[x].page && HEAP_REF(x) == 2 && sas_v(d)[0].i == x,
		 "SB4 the bad payload came back as %s", sas_desc(sas_v(d)[0].i));
	XC_CHECK(!sas_serialize(d, "sb4a.dat", msg, sizeof msg) && strstr(msg, "invalid string handle"),
		 "SB4 the save of the bad payload was not refused as before");
	int none = sas_dmi_constructed(NULL, 1);
	sas_setter(lg, none);
	XC_CHECK(sas_v(d)[0].i == -1 && sas_v(d)[1].i == 1 && HEAP_REF(x) == 1,
		 "SB4 after the setter with none: (%s, %d), old slot %s", sas_desc(sas_v(d)[0].i), sas_v(d)[1].i, sas_desc(x));
	sas_check_written("SB4 none", d, NULL, 1);
	int with = sas_dmi_constructed(SAS_TEXT2, 1);
	sas_setter(lg, with);
	printf("  SB4 after the setter with music: (%s, %d, %d)\n", sas_desc(sas_v(d)[0].i), sas_v(d)[1].i, sas_v(d)[2].i);
	XC_CHECK(sas_is_str(sas_v(d)[0].i, SAS_TEXT2), "SB4 the payload is %s", sas_desc(sas_v(d)[0].i));
	sas_check_written("SB4 music", d, SAS_TEXT2, 1);
	sp_remove_dir();
}

static void sasb5(void)
{
	static char msg[8192];
	const char *img = getenv("XS4_SAS_IMAGE");
	if (!img || !img[0])
		xc_env_fail("XS4_SAS_IMAGE is not set (the case list leaves SB5 out then)");
	sasb_setup();
	/* Copy the given copy into the case's own folder; read only there. */
	char dst[PATH_MAX];
	snprintf(dst, sizeof dst, "%s/sb5.asd", sp_dir);
	FILE *in = fopen(img, "rb"), *out = fopen(dst, "wb");
	if (!in || !out)
		xc_env_fail("cannot copy the image");
	char buf[65536];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, in)) > 0)
		fwrite(buf, 1, n, out);
	fclose(in);
	fclose(out);
	struct rsave *rs = ri_read_rsave("sb5.asd");
	if (!rs)
		xc_env_fail("cannot read the image's key");
	char key[256];
	snprintf(key, sizeof key, "%s", rs->key);
	rsave_free(rs);
	xc_ready();
	XC_CHECK(vm_load_image(key, "sb5.asd"), "SB5 the image was not read back");
	int lgs = sas_struct("LocalGame");
	int lg = -1;
	struct page *g = heap[global_page_slot].page;
	for (int i = 0; g && i < ain->nr_globals && i < g->nr_vars; i++) {
		const struct ain_type *t = &ain->globals[i].type;
		while (t && (t->data == AIN_OPTION || t->data == AIN_WRAP))
			t = t->array_type;
		if (!t || t->data != AIN_STRUCT || t->struc != lgs)
			continue;
		int s = ss_struct_slot(g->values[i].i);
		if (s > 0 && heap[s].page->index == lgs)
			lg = s;
	}
	XC_CHECK(lg > 0, "SB5 no LocalGame among the globals");
	if (lg <= 0)
		return;
	int m = sas_localgame_member(lg);
	int d = sas_v(lg)[m].i;
	int x = page_index_valid(d) && heap[d].page ? sas_v(d)[0].i : -1;
	int xref = x > 0 && (size_t)x < heap_size ? HEAP_REF(x) : -1;
	printf("  SB5 LocalGame %d member %d: %s = (%s, %d, %d)\n", lg, m, sas_desc(d), sas_desc(x),
	       page_index_valid(d) ? sas_v(d)[1].i : -9, page_index_valid(d) ? sas_v(d)[2].i : -9);
	XC_CHECK(x > 0 && heap[x].type == VM_PAGE && !heap[x].page, "SB5 the payload is not the bad slot the image has");
	XC_CHECK(!sas_serialize(d, "sb5a.dat", msg, sizeof msg) && strstr(msg, "invalid string handle"),
		 "SB5 the save of the image's payload was not refused as before");
	int none = sas_dmi_constructed(NULL, 0);
	sas_setter(lg, none);
	XC_CHECK(sas_v(d)[0].i == -1 && sas_v(d)[1].i == 1 && HEAP_REF(x) == xref - 1,
		 "SB5 after the setter with none: (%s, %d), old slot %s (was ref %d)", sas_desc(sas_v(d)[0].i), sas_v(d)[1].i,
		 sas_desc(x), xref);
	XC_CHECK(sas_serialize(lg, "sb5b.dat", msg, sizeof msg), "SB5 LocalGame cannot be saved after the setter with none");
	int with = sas_dmi_constructed(SAS_TEXT2, 1);
	sas_setter(lg, with);
	printf("  SB5 after the setter with music: (%s, %d, %d)\n", sas_desc(sas_v(d)[0].i), sas_v(d)[1].i, sas_v(d)[2].i);
	XC_CHECK(sas_is_str(sas_v(d)[0].i, SAS_TEXT2), "SB5 the payload is %s", sas_desc(sas_v(d)[0].i));
	sas_check_written("SB5 music", d, SAS_TEXT2, 1);
	XC_CHECK(sas_serialize(lg, "sb5c.dat", msg, sizeof msg), "SB5 LocalGame cannot be saved after the setter with music");
	sp_remove_dir();
}

static int test_struct_assign_string(void)
{
	static const struct xc_case cases[] = {
		{ "SA1", sas1 }, { "SA2", sas2 }, { "SA3", sas3 }, { "SA4", sas4 }, { "SA5", sas5 },
		{ "SA6", sas6 }, { "SA7", sas7 }, { "SA8", sas8 }, { "SA9", sas9 }, { "SA10", sas10 },
		{ "SA11", sas11 }, { "SA12", sas12 }, { "SA13", sas13 }, { "SA14", sas14 }, { "SA15", sas15 },
		{ "SA16", sas16 }, { "SA17", sas17 }, { "SA18", sas18 }, { "SA19", sas19 }, { "SA20", sas20 },
		{ "SA21", sas21 }, { "SA22", sas22 }, { "SA23", sas23 }, { "SA24", sas24 }, { "SA25", sas25 },
		{ "SA26", sas26 }, { "SA27", sas27 }, { "SA28", sas28 }, { "SA29", sas29 },
		{ "SB1", sasb1 }, { "SB2", sasb2 }, { "SB3", sasb3 }, { "SB4", sasb4 },
		{ "SB5", sasb5 }, /* last: left out without XS4_SAS_IMAGE */
	};
	const char *img = getenv("XS4_SAS_IMAGE");
	const bool given = img && img[0];
	int n = (int)(sizeof cases / sizeof cases[0]);
	if (!given)
		n--;
	printf("STRUCT-ASSIGN-STRING image (XS4_SAS_IMAGE): %s\n",
	       given ? "given" : "not given; SB5 is not run and not counted");
	return xc_run("STRUCT-ASSIGN-STRING", cases, n, 120);
}
