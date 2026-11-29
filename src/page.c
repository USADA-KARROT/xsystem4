/* Copyright (C) 2019 Nunuhara Cabbage <nunuhara@haniwa.technology>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#include <stdio.h>
#include <string.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif
#include "system4.h"
#include "system4/ain.h"
#include "system4/hashtable.h"
#include "system4/string.h"
#include "vm.h"
#include "vm/heap.h"
#include "vm/page.h"
#include "serialize_struct.h"
#include "xsystem4.h"

#define NR_CACHES 64
#define CACHE_SIZE 256

static const char *pagetype_strtab[] = {
	[GLOBAL_PAGE] = "GLOBAL_PAGE",
	[LOCAL_PAGE] = "LOCAL_PAGE",
	[STRUCT_PAGE] = "STRUCT_PAGE",
	[ARRAY_PAGE] = "ARRAY_PAGE",
	[DELEGATE_PAGE] = "DELEGATE_PAGE",
};

const char *pagetype_string(enum page_type type)
{
	if (type < NR_PAGE_TYPES)
		return pagetype_strtab[type];
	return "INVALID PAGE TYPE";
}

struct page_cache {
	unsigned int cached;
	struct page *pages[CACHE_SIZE];
};

struct page_cache page_cache[NR_CACHES];

struct page *_alloc_page(int nr_vars)
{
	int cache_nr = nr_vars - 1;
	if (cache_nr >= 0 && cache_nr < NR_CACHES && page_cache[cache_nr].cached) {
		struct page *page = page_cache[cache_nr].pages[--page_cache[cache_nr].cached];
		memset(page->values, 0, sizeof(union vm_value) * nr_vars);
		return page;
	}
	return xcalloc(1, sizeof(struct page) + sizeof(union vm_value) * nr_vars);
}

void free_page(struct page *page)
{
	int cache_no = page->nr_vars - 1;
	if (cache_no < 0 || cache_no >= NR_CACHES || page_cache[cache_no].cached >= CACHE_SIZE) {
		free(page);
		return;
	}
	page_cache[cache_no].pages[page_cache[cache_no].cached++] = page;
}

struct page *alloc_page(enum page_type type, int type_index, int nr_vars)
{
	struct page *page = _alloc_page(nr_vars);
	page->type = type;
	page->index = type_index;
	page->nr_vars = nr_vars;
	// A cached page keeps its old metadata; a multi-slot layout must be
	// set by whoever knows it (X_A_INIT, the Array library), never found.
	page->array.elem_slots = 0;
	// A new delegate has no call in progress (also a copy: copy_page
	// starts from here).
	if (type == DELEGATE_PAGE)
		page->dg.cursor = page->dg.limit = 0;
	return page;
}

union vm_value variable_initval(enum ain_data_type type)
{
	int slot;
	switch (type) {
	case AIN_STRING:
		slot = heap_alloc_slot(VM_STRING);
		heap[slot].s = string_ref(&EMPTY_STRING);
		return (union vm_value) { .i = slot };
	case AIN_STRUCT:
	case AIN_REF_TYPE:
	case AIN_IFACE:
		return (union vm_value) { .i = -1 };
	case AIN_ARRAY_TYPE:
	case AIN_ARRAY: // v14 generic array
		slot = heap_alloc_slot(VM_PAGE);
		heap_set_page(slot, NULL);
		return (union vm_value) { .i = slot };
	case AIN_DELEGATE:
		// v14: allocate a proper empty DELEGATE_PAGE so that
		// Delegate.Empty() and delegate_numof() work correctly.
		// A NULL page is treated as "not a delegate" by
		// heap_get_delegate_page(), causing valid delegate slots
		// to be cleaned up by event dispatch loops.
		slot = heap_alloc_slot(VM_PAGE);
		heap_set_page(slot, alloc_page(DELEGATE_PAGE, 0, 0));
		return (union vm_value) { .i = slot };
	case AIN_WRAP: {
		// Allocate a 1-element wrap page with uninitialized inner value
		slot = heap_alloc_slot(VM_PAGE);
		struct page *wrap = alloc_page(STRUCT_PAGE, -1, 1);
		wrap->values[0].i = -1;
		heap_set_page(slot, wrap);
		return (union vm_value) { .i = slot };
	}
	case AIN_FUNC_TYPE:
		// Match upstream below the v11 format boundary; retain v11-v13
		// behavior until those games can be checked.
		if (ain->version < 11)
			return (union vm_value) { .i = 0 };
		// fallthrough
	case AIN_IFACE_WRAP:
	case AIN_OPTION:
		// v14 types that need heap slots (like delegate/array)
		slot = heap_alloc_slot(VM_PAGE);
		heap_set_page(slot, NULL);
		return (union vm_value) { .i = slot };
	default: {
		static int initval_warn = 0;
		// Log unexpected types that might need heap slot allocation
		if (type != AIN_INT && type != AIN_FLOAT && type != AIN_BOOL
		    && type != AIN_LONG_INT && type != AIN_VOID
		    && type != AIN_ENUM && type != AIN_ENUM2
		    && type != AIN_HLL_PARAM && type != AIN_HLL_FUNC
		    && type != AIN_IFACE
		    && initval_warn++ < 1)
			WARNING("variable_initval: unhandled type %d → 0", type);
		return (union vm_value) { .i = 0 };
	}
	}
}

void variable_fini(union vm_value v, enum ain_data_type type, bool call_dtor)
{
	// Keep this paired with variable_initval's version boundary.
	if (type == AIN_FUNC_TYPE && ain->version < 11)
		return;
	switch (type) {
	case AIN_STRING:
	case AIN_STRUCT:
	case AIN_DELEGATE:
	case AIN_FUNC_TYPE:
	case AIN_ARRAY_TYPE:
	case AIN_ARRAY:
	case AIN_WRAP:
	case AIN_IFACE_WRAP:
	case AIN_OPTION:
	case AIN_REF_TYPE:
	case AIN_IFACE:
		if (v.i == -1)
			break;
		if (call_dtor)
			heap_unref(v.i);
		else
			exit_unref(v.i);
		break;
	default:
		break;
	}
}

enum ain_data_type array_type(enum ain_data_type type)
{
	switch (type) {
	case AIN_ARRAY_INT:
	case AIN_REF_ARRAY_INT:
		return AIN_INT;
	case AIN_ARRAY_FLOAT:
	case AIN_REF_ARRAY_FLOAT:
		return AIN_FLOAT;
	case AIN_ARRAY_STRING:
	case AIN_REF_ARRAY_STRING:
		return AIN_STRING;
	case AIN_ARRAY_STRUCT:
	case AIN_REF_ARRAY_STRUCT:
		return AIN_STRUCT;
	case AIN_ARRAY_FUNC_TYPE:
	case AIN_REF_ARRAY_FUNC_TYPE:
		return AIN_FUNC_TYPE;
	case AIN_ARRAY_BOOL:
	case AIN_REF_ARRAY_BOOL:
		return AIN_BOOL;
	case AIN_ARRAY_LONG_INT:
	case AIN_REF_ARRAY_LONG_INT:
		return AIN_LONG_INT;
	case AIN_ARRAY_DELEGATE:
	case AIN_REF_ARRAY_DELEGATE:
		return AIN_DELEGATE;
	case AIN_ARRAY:
	case AIN_REF_ARRAY:
		// v14 generic array — element type is erased at type level.
		// Return AIN_STRUCT so that copy_page/vm_copy treats elements
		// as heap references (with heap_ref/heap_unref). Without this,
		// copied generic arrays lose references to inner objects
		// (strings, structs, delegates) causing use-after-free.
		return AIN_STRUCT;
	default:
		return type;
	}
}

/*
 * The page type of an array whose declared element is a value: int, bool and
 * enum elements take an int array, float elements a float array. AIN_VOID
 * when the element is not one of these. The original array keeps the
 * declared element type (0x679350) and releases or copies int, float, bool
 * and enum (10, 11, 47, 92) elements without touching the heap (0x680270 ->
 * 0x656c10, 0x67ffb0); a generic page here would take them for heap slots.
 * Used to make pages by struct member init, X_A_INIT and DeserializeStruct.
 */
enum ain_data_type array_value_page_type(const struct ain_type *elem)
{
	if (!elem)
		return AIN_VOID;
	switch (elem->data) {
	case AIN_INT:
	case AIN_BOOL:
	case AIN_ENUM:
		return AIN_ARRAY_INT;
	case AIN_FLOAT:
		return AIN_ARRAY_FLOAT;
	default:
		return AIN_VOID;
	}
}

// v14: check if member is wrap<struct> (inheritance or contained struct).
static bool is_wrap_struct(struct ain_variable *member)
{
	return member->type.data == AIN_WRAP &&
	       member->type.array_type &&
	       member->type.array_type->data == AIN_STRUCT &&
	       member->type.struc >= 0;
}

// v14: resolve the struct that owns a given slot index, walking the
// inheritance chain.  Returns the ain_variable for the member, or NULL.
static struct ain_variable *resolve_struct_member(int struct_no, int varno)
{
	while (struct_no >= 0 && struct_no < ain->nr_structures) {
		struct ain_struct *s = &ain->structures[struct_no];
		if (varno >= 0 && varno < s->nr_members)
			return &s->members[varno];
		// Walk to base class via wrap<struct> at member[0]
		if (ain->version >= 14 && s->nr_members > 0 &&
		    s->members[0].type.data == AIN_WRAP &&
		    s->members[0].type.array_type &&
		    s->members[0].type.array_type->data == AIN_STRUCT) {
			struct_no = s->members[0].type.struc;
		} else {
			return NULL;
		}
	}
	return NULL;
}

// Return the complete declaration, including v14 generic array subtypes.
const struct ain_type *variable_decltype(struct page *page, int varno)
{
	if (varno < 0) return NULL;
	switch (page->type) {
	case GLOBAL_PAGE:
		return varno < ain->nr_globals ? &ain->globals[varno].type : NULL;
	case LOCAL_PAGE:
		if (page->index < 0 || page->index >= ain->nr_functions) return NULL;
		return varno < ain->functions[page->index].nr_vars
			? &ain->functions[page->index].vars[varno].type : NULL;
	case STRUCT_PAGE: {
		struct ain_variable *member = resolve_struct_member(page->index, varno);
		return member ? &member->type : NULL;
	}
	default: return NULL;
	}
}

enum ain_data_type variable_type(struct page *page, int varno, int *struct_type, int *array_rank)
{
	if (struct_type) *struct_type = -1;
	if (array_rank) *array_rank = 0;
	switch (page->type) {
	case GLOBAL_PAGE:
		if (varno < 0 || varno >= ain->nr_globals) return AIN_VOID;
		if (struct_type)
			*struct_type = ain->globals[varno].type.struc;
		if (array_rank)
			*array_rank = ain->globals[varno].type.rank;
		return ain->globals[varno].type.data;
	case LOCAL_PAGE:
		if (page->index < 0 || page->index >= ain->nr_functions) return AIN_VOID;
		if (varno < 0 || varno >= ain->functions[page->index].nr_vars) return AIN_VOID;
		if (struct_type)
			*struct_type = ain->functions[page->index].vars[varno].type.struc;
		if (array_rank)
			*array_rank = ain->functions[page->index].vars[varno].type.rank;
		return ain->functions[page->index].vars[varno].type.data;
	case STRUCT_PAGE: {
		if (page->index < 0 || page->index >= ain->nr_structures) return AIN_VOID;
		if (varno < 0) return AIN_VOID;
		struct ain_variable *m = resolve_struct_member(page->index, varno);
		if (!m) return AIN_VOID;
		if (struct_type)
			*struct_type = m->type.struc;
		if (array_rank)
			*array_rank = m->type.rank;
		return m->type.data;
	}
	case ARRAY_PAGE:
		// The slots after the first of a multi-slot element (a vtable
		// offset, an option flag) are values, not references. The
		// original array knows its element type (the description at
		// page +0x2c; +0x48 is the slot count 0x653420 derives from
		// it) and releases an element through it (0x680270); the
		// bytecode retains only the object (SP_INC) and so does the
		// Array library. An offset above 1 must not be taken for a heap
		// slot by the page's teardown, its copy or X_OP_SET.
		if (page->array.elem_slots > 1 && page->array.rank <= 1
		    && varno % page->array.elem_slots != 0)
			return AIN_VOID;
		if (struct_type)
			*struct_type = page->array.struct_type;
		if (array_rank)
			*array_rank = page->array.rank - 1;
		return page->array.rank > 1 ? page->a_type : array_type(page->a_type);
	case DELEGATE_PAGE:
		// v14 entries are (object, function, environment): only the
		// environment is owned (see delegate_page_register).
		if (ain->version >= 14 && varno >= 0 && varno < page->nr_vars)
			return varno % 3 == 2 ? AIN_REF_INT : AIN_VOID;
		// Pre-v14 method targets are weak; the third word is a sequence.
		return AIN_VOID;
	}
	return AIN_VOID;
}

void variable_set(struct page *page, int varno, enum ain_data_type type, union vm_value val)
{
	variable_fini(page->values[varno], type, true);
	page->values[varno] = val;
}

// v14 option<T> keeps T's value in its first slot. Only reference payloads
// own a heap slot; an int/float/bool/enum payload is a plain value and must
// never be ref'd, unref'd or deep-copied. Every path that ref-counts an
// AIN_OPTION slot (ASSIGN, X_OP_SET, delete_page_vars, copy_page) checks this.
bool ain_option_type_is_value(const struct ain_type *t)
{
	if (!t || ain->version < 14 || t->data != AIN_OPTION)
		return false;
	while (t && (t->data == AIN_OPTION || t->data == AIN_UNKNOWN_TYPE_87))
		t = t->array_type;
	if (!t)
		return false;
	switch (t->data) {
	case AIN_INT: case AIN_FLOAT: case AIN_BOOL: case AIN_LONG_INT:
	case AIN_ENUM: case AIN_ENUM2:
		return true;
	default:
		return false;
	}
}

bool variable_option_is_value(struct page *page, int varno)
{
	return page && ain_option_type_is_value(variable_decltype(page, varno));
}

void delete_page_vars(struct page *page)
{
	for (int i = page->nr_vars - 1; i >= 0; i--) {
		enum ain_data_type type = variable_type(page, i, NULL, NULL);
		if (type == AIN_OPTION && variable_option_is_value(page, i))
			continue;
		variable_fini(page->values[i], type, true);
	}
}

void delete_page(int slot)
{
	if (unlikely(slot == 0)) {
		WARNING("delete_page: BUG! attempt to delete slot 0 (global page)");
		return;
	}
	struct page *page = heap[slot].page;
	if (!page)
		return;
	// Validate page before freeing
	if (page->type >= NR_PAGE_TYPES || page->nr_vars < 0 || page->nr_vars > 1000000) {
		heap[slot].page = NULL;
		return;  // corrupted page — leak memory rather than crash
	}
	if (page->type == STRUCT_PAGE) {
		// Validate struct index before calling destructor
		if (page->index >= 0 && page->index < ain->nr_structures) {
			// Destructor needs heap[slot].page and ref > 0 for PUSHSTRUCTPAGE/X_REF.
			// heap_unref already set ref=0 before calling us. Temporarily boost ref
			// to a high value so X_REF works and accidental re-unref won't re-enter.
			heap[slot].ref = 1 << 16;
			delete_struct(page->index, slot);
			heap[slot].ref = 0;
		}
	}
	heap[slot].page = NULL;
	delete_page_vars(page);
	free_page(page);
}

/*
 * Recursively copy a page.
 */
static int copy_depth = 0;
static int copy_calls = 0;
#define COPY_MAX_DEPTH 15
#define COPY_MAX_CALLS 10000

static bool type_is_heap_ref(enum ain_data_type type)
{
	switch (type) {
	case AIN_REF_INT:
		return ain->version >= 14;
	case AIN_STRUCT:
	case AIN_REF_STRUCT:
	case AIN_STRING:
	case AIN_REF_STRING:
	case AIN_DELEGATE:
	case AIN_REF_DELEGATE:
		return true;
	default:
		// Array types and other compound types
		return (type >= 50 && type < 80);
	}
}

static struct page *copy_page_shallow(struct page *src)
{
	struct page *stub = alloc_page(src->type, src->index, src->nr_vars);
	stub->array = src->array;
	for (int i = 0; i < src->nr_vars; i++) {
		enum ain_data_type type = variable_type(src, i, NULL, NULL);
		if (type_is_heap_ref(type)) {
			if (src->values[i].i > 0 && heap_index_valid(src->values[i].i)) {
				heap_ref(src->values[i].i);
				stub->values[i] = src->values[i];
			} else {
				stub->values[i].i = 0;
			}
		} else {
			stub->values[i] = src->values[i];
		}
	}
	return stub;
}

/*
 * v14: how a member declared as an option or a wrap of a string is copied.
 * Its first slot holds a string, not a page, so it must go by the declared
 * payload, as the original's member assignment does (0x656d60):
 *   - option<string>: the flag is moved, and with a value the text is written
 *     into the destination's own string (0x656da8 -> 0x656e4f); not shared.
 *     Returns AIN_STRING: a string payload is copied into a new string slot
 *     (copy_page makes a new page; the original writes into the string
 *     object the destination already has).
 *   - wrap<string>, also inside an option (option<wrap<string>>): the object
 *     is shared and retained once more (0x656f7c). Returns AIN_WRAP.
 * AIN_VOID for any other member (copied by vm_copy, whose v14 string rule
 * applies to a string slot); the flag slot behind an option is moved as before.
 * copy_string_payload then goes by the slot the payload actually holds.
 */
static enum ain_data_type option_wrap_string_payload(const struct ain_type *t)
{
	if (!t || ain->version < 14 || (t->data != AIN_OPTION && t->data != AIN_WRAP))
		return AIN_VOID;
	bool wrapped = false;
	while (t && (t->data == AIN_OPTION || t->data == AIN_WRAP)) {
		wrapped |= t->data == AIN_WRAP;
		t = t->array_type;
	}
	if (!t || t->data != AIN_STRING)
		return AIN_VOID;
	return wrapped ? AIN_WRAP : AIN_STRING;
}

/*
 * The payload of such a member; how is what option_wrap_string_payload gave,
 * type the member's own type (AIN_OPTION or AIN_WRAP). By the slot it holds:
 *   - 0 or below (-1 is none): moved as it is.
 *   - a live string: option<string> gets a new string with the same text;
 *     through a wrap the slot is shared and retained once more.
 *   - option<string> and a page slot without a page (an image of an earlier
 *     build can hold one there), or a handle above 0 that is not live: a new
 *     empty string, which is what either reads as (a plain string member
 *     gets the same for a handle that is not live); it can be saved.
 *   - anything else: vm_copy(v, type), as before the change. Through a wrap
 *     that is every slot but a live string: a handle that is not live is
 *     moved as it is and not retained, and a page slot is copied as a page
 *     (one without a page gives another page slot without a page). For
 *     option<string> it is a live slot of another kind, such as a page with
 *     a page there.
 */
static union vm_value copy_string_payload(union vm_value v, enum ain_data_type how,
					  enum ain_data_type type)
{
	if (v.i <= 0)
		return v;
	bool live = heap_index_valid(v.i);
	if (live && heap[v.i].type == VM_STRING) {
		if (how == AIN_WRAP) {
			heap_ref(v.i);
			return v;
		}
		return vm_copy(v, AIN_STRING);
	}
	if (how == AIN_STRING && (!live || (heap[v.i].type == VM_PAGE && !heap[v.i].page)))
		return (union vm_value) { .i = vm_string_ref(&EMPTY_STRING) };
	return vm_copy(v, type);
}

/*
 * v14: how a member that holds an object the original shares is copied. The
 * original's member assignment (0x656d60) moves the slots of a wrap and an
 * interface (and of type 87), retains the new object and releases the
 * old one (0x656f7c); only the first slot is counted (an interface or a wrap
 * of an interface wrap takes two, 0x653420 and 0x6537e0, and the second, a
 * vtable offset, is a void member of its own here, moved as any other). An
 * option moves its flag and then goes by its inner type (0x656da8), so an
 * option of one of these shares too. An array is assigned element by
 * element into the destination's own array (0x656f45 -> 0x67ffb0 ->
 * 0x6801d0 -> 0x656d60), so a wrap or interface element is shared as well,
 * also inside an option element.
 *   SHARE_OBJECT  : a member declared as a wrap (not of a string: those go
 *                   by option_wrap_string_payload, checked first), an
 *                   interface, an interface wrap, or an option of one of
 *                   these.
 *   SHARE_ELEMENTS: a member declared as an array (rank 1) whose elements
 *                   are such wraps or interfaces, or options of them.
 * Not as the original: an interface wrap as a member itself (also in an
 * option) is shared here, where the original fails the assignment (its type
 * is beyond the table, 0x656d91); type 87 is not taken here (also not inside
 * an option), so it is copied as before; the elements of an array of wraps
 * of a string get new strings. This game's AIN has none of these members.
 * Every other member is copied as before (nested struct values, options of a
 * struct, delegates, strings and other arrays are new objects here; the
 * original writes them into the destination's own objects).
 */
enum share_kind { SHARE_NONE, SHARE_OBJECT, SHARE_ELEMENTS };

/* The member types member_share_kind can take (it reads the declaration,
 * whose data is what variable_type gives for a struct, local or global
 * page), so that most members skip the lookup. */
static bool type_may_share(enum ain_data_type type)
{
	return type == AIN_WRAP || type == AIN_OPTION || type == AIN_IFACE || type == AIN_IFACE_WRAP
		|| type == AIN_ARRAY;
}

static bool type_is_shared_object(const struct ain_type *t, bool through_option)
{
	while (through_option && t && t->data == AIN_OPTION)
		t = t->array_type;
	if (!t)
		return false;
	switch (t->data) {
	case AIN_IFACE:
	case AIN_IFACE_WRAP:
		return true;
	case AIN_WRAP:
		for (const struct ain_type *in = t->array_type; in; in = in->array_type) {
			if (in->data == AIN_STRING)
				return false;
			if (in->data != AIN_OPTION && in->data != AIN_WRAP)
				break;
		}
		return true;
	default:
		return false;
	}
}

/* *layout: for an array of options, the slots one element takes (the value
 * slots and the flag last); 0 for any other array. */
static enum share_kind member_share_kind(struct page *page, int varno, int *layout)
{
	*layout = 0;
	if (ain->version < 14)
		return SHARE_NONE;
	const struct ain_type *t = variable_decltype(page, varno);
	if (!t)
		return SHARE_NONE;
	if (type_is_shared_object(t, true))
		return SHARE_OBJECT;
	const struct ain_type *e = t->array_type;
	if (t->data != AIN_ARRAY || t->rank > 1 || !e)
		return SHARE_NONE;
	if ((e->data == AIN_WRAP || e->data == AIN_IFACE) && type_is_shared_object(e, false))
		return SHARE_ELEMENTS;
	if (e->data == AIN_OPTION && type_is_shared_object(e, true)) {
		*layout = ss_type_slot_count(e);
		return SHARE_ELEMENTS;
	}
	return SHARE_NONE;
}

/*
 * The slot of a shared object, by what it holds: a live page slot (also one
 * without a page) is shared and retained once more; anything else goes to
 * vm_copy as before (0 or below and a handle that is not live are moved as
 * they are and not retained, a live string slot gets a new string).
 */
static union vm_value share_payload(union vm_value v, enum ain_data_type type)
{
	if (v.i > 0 && heap_index_valid(v.i) && heap[v.i].type == VM_PAGE) {
		heap_ref(v.i);
		return v;
	}
	return vm_copy(v, type);
}

/*
 * A member declared as an array of shared objects: a new array page with the
 * same layout and the same values, each element slot that the page's own
 * teardown releases (variable_type, not AIN_VOID) going through
 * share_payload. Only a live slot holding a generic rank-1 array page (the
 * page such a declaration gets) and, for options (layout above 1), only a
 * page that records that layout (elem_slots, so the flags are void slots,
 * moved); any other slot goes to vm_copy as before.
 */
static union vm_value share_elements(union vm_value v, enum ain_data_type type, int layout)
{
	if (v.i <= 0 || !heap_index_valid(v.i) || heap[v.i].type != VM_PAGE)
		return vm_copy(v, type);
	struct page *a = heap[v.i].page;
	if (!a || a->type != ARRAY_PAGE || a->array.rank > 1
	    || (a->a_type != AIN_ARRAY && a->a_type != AIN_REF_ARRAY))
		return vm_copy(v, type);
	if (layout && (layout < 2 || a->array.elem_slots != layout || a->nr_vars % layout))
		return vm_copy(v, type);
	struct page *dst = alloc_page(ARRAY_PAGE, a->index, a->nr_vars);
	dst->array = a->array;
	for (int i = 0; i < a->nr_vars; i++) {
		enum ain_data_type et = variable_type(a, i, NULL, NULL);
		dst->values[i] = et == AIN_VOID ? a->values[i] : share_payload(a->values[i], et);
	}
	return (union vm_value) { .i = heap_alloc_page(dst) };
}

struct page *copy_page(struct page *src)
{
	if (!src)
		return NULL;
	// Validate page before copying
	if (src->type >= NR_PAGE_TYPES || src->nr_vars < 0 || src->nr_vars > 1000000) {
		static int cp_corrupt_warn = 0;
		if (cp_corrupt_warn++ < 1)
			WARNING("copy_page: corrupted page type=%d nr_vars=%d, returning empty page",
				src->type, src->nr_vars);
		return alloc_page(0, 0, 0);
	}
	bool is_top = (copy_depth == 0);
	if (is_top) copy_calls = 0;
	copy_depth++;
	copy_calls++;
	if (copy_depth > COPY_MAX_DEPTH || copy_calls > COPY_MAX_CALLS) {
		static int cp_limit_warn = 0;
		if (cp_limit_warn++ < 1)
			WARNING("copy_page: limit hit (depth=%d calls=%d), returning shallow copy", copy_depth, copy_calls);
		struct page *result = copy_page_shallow(src);
		copy_depth--;
		return result;
	}
	struct page *dst = alloc_page(src->type, src->index, src->nr_vars);
	dst->array = src->array;

	for (int i = 0; i < src->nr_vars; i++) {
		enum ain_data_type type = variable_type(src, i, NULL, NULL);
		enum ain_data_type payload = type == AIN_OPTION || type == AIN_WRAP
			? option_wrap_string_payload(variable_decltype(src, i)) : AIN_VOID;
		enum share_kind share = SHARE_NONE;
		int layout = 0;
		if (type == AIN_OPTION && variable_option_is_value(src, i))
			dst->values[i] = src->values[i];
		else if (payload != AIN_VOID)
			dst->values[i] = copy_string_payload(src->values[i], payload, type);
		else if (type_may_share(type) && (share = member_share_kind(src, i, &layout)) == SHARE_OBJECT)
			dst->values[i] = share_payload(src->values[i], type);
		else if (share == SHARE_ELEMENTS)
			dst->values[i] = share_elements(src->values[i], type, layout);
		else
			dst->values[i] = vm_copy(src->values[i], type);
	}
	copy_depth--;
	return dst;
}

// Initialize a single page slot based on its type (v14).
static void init_struct_slot(struct page *page, int idx, struct ain_variable *member)
{
	if (member->type.data == AIN_STRUCT) {
		// v14 generated initialization emits DELETE; NEW; X_ASSIGN for
		// object members. An eager allocation has not run its constructor
		// and must not be destroyed by that initial DELETE.
		page->values[idx].i = ain->version >= 14 ? -1 : alloc_struct(member->type.struc);
	} else if (ain->version >= 14 && is_wrap_struct(member)) {
		// v14: wrap<struct> — allocate inner struct.
		// This handles both inheritance (member[0]) and contained structs.
		page->values[idx].i = alloc_struct(member->type.struc);
	} else if (ain->version >= 14) {
		switch (member->type.data) {
		case AIN_ARRAY_TYPE:
		case AIN_ARRAY: {
			// v14: allocate empty array page (nr_vars=0) for array members.
			// Bytecode writes to elements via X_ASSIGN; stack_pop_var auto-grows.
			// For AIN_ARRAY_TYPE cases, member->type.data is already the
			// concrete container type (AIN_ARRAY_INT, AIN_ARRAY_FLOAT, etc.).
			// For generic AIN_ARRAY, try subtype or default to AIN_ARRAY.
			// A value element (enum included) takes the page X_A_INIT
			// gives the same declaration (0x6569dd -> 0x679350).
			enum ain_data_type arr_dtype = member->type.data;
			if (arr_dtype == AIN_ARRAY && member->type.array_type) {
				enum ain_data_type value = array_value_page_type(member->type.array_type);
				if (value != AIN_VOID)
					arr_dtype = value;
				else if (member->type.array_type->data == AIN_STRING)
					arr_dtype = AIN_ARRAY_STRING;
				else if (member->type.array_type->data == AIN_STRUCT)
					arr_dtype = AIN_ARRAY_STRUCT;
			}
			union vm_value zero_dim = { .i = 0 };
			struct page *arr = alloc_array(1, &zero_dim, arr_dtype,
				member->type.struc, false);
			int arr_slot = heap_alloc_slot(VM_PAGE);
			heap_set_page(arr_slot, arr);
			page->values[idx].i = arr_slot;
			break;
		}
		case AIN_STRING:
		case AIN_DELEGATE:
		case AIN_FUNC_TYPE:
		case AIN_WRAP:
		case AIN_IFACE_WRAP:
		case AIN_OPTION:
		case AIN_REF_TYPE:
		case AIN_IFACE:
			page->values[idx].i = -1;
			break;
		default:
			page->values[idx].i = 0;
			break;
		}
	} else {
		page->values[idx] = variable_initval(member->type.data);
	}
}

/*
 * A new object's option member is none. The original initializes the members
 * of every object it allocates (0x679db0 -> 0x656b10): strings, structs,
 * delegates and arrays are -1, and the rest go by type (0x656970), where an
 * option (0x656a44) gets -1 in every slot but its last and the number of its
 * option layers there (1 for option<T>); a discriminant of 0 is "has a
 * value". The slots after the first are void members of their own, which that
 * loop leaves as they are (0x6569a0). The scripts rely on it: nothing sets
 * DamageFrameMotionController.m_deadFrame (an option<int>) unless the target
 * dies, and its Update takes a value there for the frame the death starts at.
 * A 0 there reads as "has the value -1" wherever the discriminant alone is
 * read: an if-let over a value payload (int, enum), `?.` and `??`. An if-let,
 * HasValue or Unwrap over a reference payload also compares the value with
 * -1 and sees none either way.
 *
 * Returns how many of the following members were the option's own slots.
 */
static int init_struct_option(struct page *page, int idx, struct ain_struct *s)
{
	const struct ain_type *t = &s->members[idx].type;
	int slots = ss_type_slot_count(t);
	int layers = 0;
	for (const struct ain_type *o = t; o && (o->data == AIN_OPTION
			|| o->data == AIN_UNKNOWN_TYPE_87); o = o->array_type)
		layers++;
	if (slots < 2 || idx + slots > s->nr_members)
		return 0;
	for (int k = 1; k < slots; k++) {
		if (s->members[idx + k].type.data != AIN_VOID)
			return 0;
	}
	for (int k = 0; k < slots - 1; k++)
		page->values[idx + k].i = -1;
	page->values[idx + slots - 1].i = layers;
	return slots - 1;
}

static int alloc_struct_depth = 0;

int alloc_struct(int no)
{
	if (alloc_struct_depth > 50) {
		static int as_warn = 0;
		if (as_warn++ < 5)
			WARNING("alloc_struct: depth %d for struct %d '%s'",
				alloc_struct_depth, no,
				(no >= 0 && no < ain->nr_structures) ? display_game0(ain->structures[no].name) : "?");
		// Return a minimal empty struct to avoid crash
		int slot = heap_alloc_slot(VM_PAGE);
		heap_set_page(slot, alloc_page(STRUCT_PAGE, no, 0));
		return slot;
	}
	struct ain_struct *s = &ain->structures[no];
	bool has_inheritance = (ain->version >= 14 && s->nr_members > 0 &&
	    is_wrap_struct(&s->members[0]));
	int slot = heap_alloc_slot(VM_PAGE);
	heap_set_page(slot, alloc_page(STRUCT_PAGE, no, s->nr_members));
	// Initialize all members.
	heap_gc_inhibit();
	alloc_struct_depth++;
	for (int i = 0; i < s->nr_members; i++) {
		init_struct_slot(heap[slot].page, i, &s->members[i]);
		if (ain->version >= 14 && s->members[i].type.data == AIN_OPTION)
			i += init_struct_option(heap[slot].page, i, s);
	}
	alloc_struct_depth--;
	heap_gc_allow();
	return slot;
}

void init_struct(int no, int slot)
{
	if (!heap_index_valid(slot) || !heap[slot].page)
		return;
	struct ain_struct *s = &ain->structures[no];
	for (int i = 0; i < s->nr_members; i++) {
		bool is_struct = (s->members[i].type.data == AIN_STRUCT);
		bool is_wrap_s = (ain->version >= 14 && is_wrap_struct(&s->members[i]));
		if (is_struct || is_wrap_s) {
			int child = heap[slot].page->values[i].i;
			int child_type = s->members[i].type.struc;
			if (child > 0 && child_type >= 0 && child_type < ain->nr_structures) {
				init_struct(child_type, child);
			}
		}
	}
	if (s->constructor > 0 && ain->version < 14) {
		vm_call(s->constructor, slot);
	}
}

static int destructor_depth = 0;
// Objects freed by a destructor's code are destroyed before that code goes on
// (see heap_set_defer_frees), so destructors nest as deep as ownership does:
// a scene's activity wrapper releases its user components, whose activity
// wrappers release theirs. The original has no limit (reference counting in
// C++); this only guards against runaway recursion.
#define MAX_DESTRUCTOR_DEPTH 64

// Struct types whose destructors are never run. Only known-bad ones are
// listed; a destructor is not blacklisted for being long. (The v14 fork used
// to blacklist any destructor that took more than 400K instructions, as a
// "likely timed out" guard for a vm_call instruction limit that is never set.
// Since a destructor's frees are nested (heap_set_defer_frees), the count
// included every destructor it set off: the first long scene teardown
// blacklisted activity::detail::CActivityWrap@1 for good, and later scenes
// kept their activities and user components, e.g. SceneHome's Footer stayed
// in CUserComponentManager and its Observer lambda updated released parts.
// The original runs every destructor.)
static bool *dtor_blacklist = NULL;
static bool dtor_blacklist_inited = false;

static void dtor_blacklist_init(void)
{
	if (dtor_blacklist_inited) return;
	if (!ain || ain->nr_structures <= 0) return;
	dtor_blacklist_inited = true;
	dtor_blacklist = xcalloc(ain->nr_structures, sizeof(bool));
	// Pre-blacklist known-bad destructors for v14 (sound/3D systems with uninitialized deps)
	if (ain->version >= 14) {
		for (int si = 0; si < ain->nr_structures; si++) {
			const char *name = ain->structures[si].name;
			if (name && strcmp(name, "parts::detail::CParts3DLayerManager") == 0) {
				dtor_blacklist[si] = true;
			}
		}
	}
}

// A CParts page used to release "its parts" here, reading member 0 as the
// parts number. Member 0 is the <vtable> array (the number is <Number>, member
// 1), so that released whatever parts happened to be numbered like the array's
// heap slot; the destructor CParts@1 itself releases the parts when
// <AutoRelease> is set, as the original does.

void delete_struct(int no, int slot)
{
	if (no < 0 || no >= ain->nr_structures)
		return;

	struct ain_struct *s = &ain->structures[no];
	if (s->destructor > 0 && s->destructor < ain->nr_functions) {
		if (destructor_depth >= MAX_DESTRUCTOR_DEPTH) {
			static int depth_warn = 0;
			if (depth_warn++ < 5)
				WARNING("delete_struct: destructor '%s' skipped at depth %d",
					display_game0(ain->functions[s->destructor].name), destructor_depth);
			return;
		}
		// Check blacklist
		if (!dtor_blacklist) dtor_blacklist_init();
		if (dtor_blacklist[no]) {
			return;
		}
		destructor_depth++;
		// v14: what the destructor lets go of is destroyed before its
		// next instruction, as in the original, not after this object:
		// CActivityWrap@1 removes the user components and then
		// releases the activity's parts, and each component's own
		// activity must be released while its parts still exist.
		bool deferred = ain->version >= 14 ? heap_set_defer_frees(false) : true;
		vm_call(s->destructor, slot);
		if (ain->version >= 14)
			heap_set_defer_frees(deferred);
		destructor_depth--;
	}
}

void create_struct(int no, union vm_value *var)
{
	var->i = alloc_struct(no);
	init_struct(no, var->i);
}

static enum ain_data_type unref_array_type(enum ain_data_type type)
{
	switch (type) {
	case AIN_REF_ARRAY_INT:       return AIN_ARRAY_INT;
	case AIN_REF_ARRAY_FLOAT:     return AIN_ARRAY_FLOAT;
	case AIN_REF_ARRAY_STRING:    return AIN_ARRAY_STRING;
	case AIN_REF_ARRAY_STRUCT:    return AIN_ARRAY_STRUCT;
	case AIN_REF_ARRAY_FUNC_TYPE: return AIN_ARRAY_FUNC_TYPE;
	case AIN_REF_ARRAY_BOOL:      return AIN_ARRAY_BOOL;
	case AIN_REF_ARRAY_LONG_INT:  return AIN_ARRAY_LONG_INT;
	case AIN_REF_ARRAY_DELEGATE:  return AIN_ARRAY_DELEGATE;
	case AIN_ARRAY_TYPE:          return type;
	case AIN_ARRAY:               return AIN_ARRAY;
	case AIN_REF_ARRAY:           return AIN_ARRAY;
	default: VM_ERROR("Attempt to array allocate non-array type");
	}
}

struct page *alloc_array(int rank, union vm_value *dimensions, enum ain_data_type data_type, int struct_type, bool init_structs)
{
	if (rank < 1)
		return NULL;

	data_type = unref_array_type(data_type);
	enum ain_data_type type = array_type(data_type);
	struct page *page = alloc_page(ARRAY_PAGE, data_type, max(0, dimensions->i));
	page->array.struct_type = struct_type;
	page->array.rank = rank;

	for (int i = 0; i < dimensions->i; i++) {
		if (rank == 1) {
			if (type == AIN_STRUCT && init_structs)
				create_struct(struct_type, &page->values[i]);
			else
				page->values[i] = variable_initval(type);
		} else {
			struct page *child = alloc_array(rank - 1, dimensions + 1, data_type, struct_type, init_structs);
			int slot = heap_alloc_slot(VM_PAGE);
			heap_set_page(slot, child);
			page->values[i].i = slot;
		}
	}
	return page;
}

struct page *realloc_array(struct page *src, int rank, union vm_value *dimensions, enum ain_data_type data_type, int struct_type, bool init_structs)
{
	if (rank < 1)
		VM_ERROR("Tried to allocate 0-rank array");
	if (!src && !dimensions->i)
		return NULL;
	if (!src)
		return alloc_array(rank, dimensions, data_type, struct_type, init_structs);
	if (src->type != ARRAY_PAGE)
		VM_ERROR("Not an array");
	if (src->array.rank != rank) {
		// v14 NEW constructors: alloc_struct pre-creates rank=1 arrays for
		// array members, but constructors may resize with different rank.
		// Allow this by re-allocating from scratch.
		{ static int ra_warn = 0; if (ra_warn++ < 1)
			WARNING("realloc_array: rank mismatch (src=%d, new=%d), re-creating",
				src->array.rank, rank);
		}
		delete_page_vars(src);
		free_page(src);
		return alloc_array(rank, dimensions, data_type, struct_type, init_structs);
	}
	if (!dimensions->i) {
		delete_page_vars(src);
		free_page(src);
		return NULL;
	}

	// if shrinking array, unref orphaned children
	if (dimensions->i < src->nr_vars) {
		for (int i = dimensions->i; i < src->nr_vars; i++) {
			variable_fini(src->values[i], variable_type(src, i, NULL, NULL), true);
		}
	}

	src = xrealloc(src, sizeof(struct page) + sizeof(union vm_value) * dimensions->i);

	// if growing array, init new children
	enum ain_data_type type = array_type(data_type);
	if (dimensions->i > src->nr_vars) {
		for (int i = src->nr_vars; i < dimensions->i; i++) {
			if (rank == 1) {
				if (type == AIN_STRUCT && init_structs)
					create_struct(struct_type, &src->values[i]);
				else
					src->values[i] = variable_initval(type);
			} else {
				struct page *child = alloc_array(rank - 1, dimensions + 1, data_type, struct_type, init_structs);
				int slot = heap_alloc_slot(VM_PAGE);
				heap_set_page(slot, child);
				src->values[i].i = slot;
			}
		}
	}

	src->nr_vars = dimensions->i;
	return src;
}

int array_numof(struct page *page, int rank)
{
	if (!page)
		return 0;
	if (rank < 1 || rank > page->array.rank)
		return 0;
	if (rank == 1) {
		return page->nr_vars;
	}
	return array_numof(heap[page->values[0].i].page, rank - 1);
}

static bool array_index_ok(struct page *array, int i)
{
	return i >= 0 && i < array->nr_vars;
}

void array_copy(struct page *dst, int dst_i, struct page *src, int src_i, int n)
{
	if (n <= 0)
		return;
	if (!dst || !src)
		VM_ERROR("Array is NULL");
	if (dst->type != ARRAY_PAGE || src->type != ARRAY_PAGE)
		VM_ERROR("Not an array");
	if (!array_index_ok(dst, dst_i) || !array_index_ok(src, src_i))
		VM_ERROR("Out of bounds array access");
	if (!array_index_ok(dst, dst_i + n - 1) || !array_index_ok(src, src_i + n - 1))
		VM_ERROR("Out of bounds array access");
	if (dst->array.rank != 1 || src->array.rank != 1) {
		// v14 generic arrays may have rank=0; treat as rank=1
		if (ain->version >= 14) {
			if (!dst->array.rank) dst->array.rank = 1;
			if (!src->array.rank) src->array.rank = 1;
		} else {
			VM_ERROR("Tried to copy to/from a multi-dimensional array");
		}
	}
	if (dst->a_type != src->a_type && ain->version < 14)
		VM_ERROR("Array types do not match");

	for (int i = 0; i < n; i++) {
		enum ain_data_type type = array_type(dst->a_type);
		variable_set(dst, dst_i+i, type, vm_copy(src->values[src_i+i], type));
	}
}

int array_fill(struct page *dst, int dst_i, int n, union vm_value v)
{
	if (!dst)
		return 0;
	if (dst->type != ARRAY_PAGE)
		VM_ERROR("Not an array");

	// clamp (dst_i, dst_i+n) to range of array
	if (dst_i < 0) {
		n += dst_i;
		dst_i = 0;
	}
	if (dst_i >= dst->nr_vars)
		return 0;
	if (dst_i + n >= dst->nr_vars)
		n = dst->nr_vars - dst_i;

	enum ain_data_type type = array_type(dst->a_type);
	for (int i = 0; i < n; i++) {
		variable_set(dst, dst_i+i, type, vm_copy(v, type));
	}
	variable_fini(v, type, true);
	return n;
}

struct page *array_pushback(struct page *dst, union vm_value v, enum ain_data_type data_type, int struct_type)
{
	if (dst) {
		if (dst->type != ARRAY_PAGE)
			VM_ERROR("Not an array");
		if (dst->array.rank != 1)
			VM_ERROR("Tried pushing to a multi-dimensional array");

		int index = dst->nr_vars;
		size_t needed = sizeof(struct page) + sizeof(union vm_value) * (index + 1);
#ifdef __APPLE__
		size_t actual = malloc_size(dst);
#else
		size_t actual = malloc_usable_size(dst);
#endif
		if (needed <= actual) {
			// Allocation already has room — skip realloc
			dst->nr_vars = index + 1;
		} else {
			// Exponential growth to amortize realloc cost
			int grow_to = (index + 1) * 2;
			if (grow_to < 16) grow_to = 16;
			dst = xrealloc(dst, sizeof(struct page) + sizeof(union vm_value) * grow_to);
			dst->nr_vars = index + 1;
		}
		// The new element holds whatever that memory held before, and
		// variable_set() finalizes the old value: a stale slot number
		// was released. Upstream gets an initial value from
		// realloc_array(); -1 is what variable_fini() leaves alone.
		dst->values[index].i = -1;
		variable_set(dst, index, array_type(data_type), v);
	} else {
		union vm_value dims[1] = { (union vm_value) { .i = 1 } };
		dst = alloc_array(1, dims, data_type, struct_type, false);
		variable_set(dst, 0, array_type(data_type), v);
	}
	return dst;
}

struct page *array_popback(struct page *dst)
{
	if (!dst)
		return NULL;
	if (dst->type != ARRAY_PAGE)
		VM_ERROR("Not an array");
	if (dst->array.rank != 1)
		VM_ERROR("Tried popping from a multi-dimensional array");

	union vm_value dims[1] = { (union vm_value) { .i = dst->nr_vars - 1 } };
	dst = realloc_array(dst, 1, dims, dst->a_type, dst->array.struct_type, false);
	return dst;
}

struct page *array_erase(struct page *page, int i, bool *success)
{
	*success = false;
	if (!page)
		return NULL;
	if (page->type != ARRAY_PAGE)
		VM_ERROR("Not an array");
	if (page->array.rank != 1)
		VM_ERROR("Tried erasing from a multi-dimensional array");
	if (!array_index_ok(page, i))
		return page;

	// if array will be empty...
	if (page->nr_vars == 1) {
		delete_page_vars(page);
		free_page(page);
		*success = true;
		return NULL;
	}

	// delete variable, shift subsequent variables, then realloc page
	variable_fini(page->values[i], array_type(page->a_type), true);
	for (int j = i + 1; j < page->nr_vars; j++) {
		page->values[j-1] = page->values[j];
	}
	page->nr_vars--;
	page = xrealloc(page, sizeof(struct page) + sizeof(union vm_value) * page->nr_vars);

	*success = true;
	return page;
}

struct page *array_insert(struct page *page, int i, union vm_value v, enum ain_data_type data_type, int struct_type)
{
	if (!page) {
		return array_pushback(NULL, v, data_type, struct_type);
	}
	if (page->type != ARRAY_PAGE)
		VM_ERROR("Not an array");
	if (page->array.rank != 1)
		VM_ERROR("Tried inserting into a multi-dimensional array");

	// NOTE: you cannot insert at the end of an array due to how i is clamped
	if (i >= page->nr_vars)
		i = page->nr_vars - 1;
	if (i < 0)
		i = 0;

	page->nr_vars++;
	page = xrealloc(page, sizeof(struct page) + sizeof(union vm_value) * page->nr_vars);
	for (int j = page->nr_vars - 1; j > i; j--) {
		page->values[j] = page->values[j-1];
	}
	page->values[i] = v;
	return page;
}

static int array_compare_int(const void *_a, const void *_b)
{
	union vm_value a = *((union vm_value*)_a);
	union vm_value b = *((union vm_value*)_b);
	return (a.i > b.i) - (a.i < b.i);
}

static int array_compare_float(const void *_a, const void *_b)
{
	union vm_value a = *((union vm_value*)_a);
	union vm_value b = *((union vm_value*)_b);
	return (a.f > b.f) - (a.f < b.f);
}

static int array_compare_string(const void *_a, const void *_b)
{
	union vm_value a = *((union vm_value*)_a);
	union vm_value b = *((union vm_value*)_b);
	return strcmp(heap_get_string(a.i)->text, heap_get_string(b.i)->text);
}

// Used for stable sorting arrays with qsort()
struct sortable {
	union vm_value v;
	int index;
};

static int current_sort_function;

static int array_compare_custom(const void *_a, const void *_b)
{
	const struct sortable *a = _a;
	const struct sortable *b = _b;
	stack_push(a->v);
	stack_push(b->v);
	vm_call(current_sort_function, -1);
	int d = stack_pop().i;
	return d ? d : a->index - b->index;
}

static int array_compare_custom_string(const void *_a, const void *_b)
{
	const struct sortable *a = _a;
	const struct sortable *b = _b;
	stack_push(vm_string_ref(heap_get_string(a->v.i)));
	stack_push(vm_string_ref(heap_get_string(b->v.i)));
	vm_call(current_sort_function, -1);
	int d = stack_pop().i;
	return d ? d : a->index - b->index;
}

void array_sort(struct page *page, int compare_fno)
{
	if (!page)
		return;

	if (compare_fno) {
		struct sortable *values = xcalloc(page->nr_vars, sizeof(struct sortable));
		for (int i = 0; i < page->nr_vars; i++) {
			values[i].v = page->values[i];
			values[i].index = i;
		}
		current_sort_function = compare_fno;
		qsort(values, page->nr_vars, sizeof(struct sortable),
			page->a_type == AIN_ARRAY_STRING ? array_compare_custom_string : array_compare_custom);
		for (int i = 0; i < page->nr_vars; i++) {
			page->values[i] = values[i].v;
		}
		free(values);
	} else {
		switch (page->a_type) {
		case AIN_ARRAY_INT:
		case AIN_ARRAY_LONG_INT:
			qsort(page->values, page->nr_vars, sizeof(union vm_value), array_compare_int);
			break;
		case AIN_ARRAY_FLOAT:
			qsort(page->values, page->nr_vars, sizeof(union vm_value), array_compare_float);
			break;
		case AIN_ARRAY_STRING:
			qsort(page->values, page->nr_vars, sizeof(union vm_value), array_compare_string);
			break;
		default:
			VM_ERROR("A_SORT(&NULL) called on ain_data_type %d", page->a_type);
		}
	}
}

static int current_sort_member;

static int array_compare_member(const void *_a, const void *_b)
{
	const struct sortable *a = _a;
	const struct sortable *b = _b;
	int32_t a_i = heap_get_page(a->v.i)->values[current_sort_member].i;
	int32_t b_i = heap_get_page(b->v.i)->values[current_sort_member].i;
	int d = (a_i > b_i) - (a_i < b_i);
	return d ? d : a->index - b->index;
}

static int array_compare_member_string(const void *_a, const void *_b)
{
	const struct sortable *a = _a;
	const struct sortable *b = _b;
	int32_t a_i = heap_get_page(a->v.i)->values[current_sort_member].i;
	int32_t b_i = heap_get_page(b->v.i)->values[current_sort_member].i;
	int d = strcmp(heap_get_string(a_i)->text, heap_get_string(b_i)->text);
	return d ? d : a->index - b->index;
}

void array_sort_mem(struct page *page, int member_no)
{
	if (!page)
		return;
	if (page->type != ARRAY_PAGE || array_type(page->a_type) != AIN_STRUCT)
		VM_ERROR("A_SORT_MEM called on something other than an array of structs");

	struct ain_struct *s = &ain->structures[page->array.struct_type];
	if (member_no < 0 || member_no >= s->nr_members)
		VM_ERROR("A_SORT_MEM called with invalid member index");

	struct sortable *values = xcalloc(page->nr_vars, sizeof(struct sortable));
	for (int i = 0; i < page->nr_vars; i++) {
		values[i].v = page->values[i];
		values[i].index = i;
	}
	current_sort_member = member_no;
	if (s->members[member_no].type.data == AIN_STRING)
		qsort(values, page->nr_vars, sizeof(struct sortable), array_compare_member_string);
	else
		qsort(values, page->nr_vars, sizeof(struct sortable), array_compare_member);
	for (int i = 0; i < page->nr_vars; i++) {
		page->values[i] = values[i].v;
	}
	free(values);
}

int array_find(struct page *page, int start, int end, union vm_value v, int compare_fno)
{
	if (!page)
		return -1;

	start = max(start, 0);
	end = min(end, page->nr_vars);

	// if no compare function given, compare integer/string values
	if (!compare_fno) {
		if (array_type(page->a_type) == AIN_STRING) {
			struct string *v_str = heap_get_string(v.i);
			for (int i = start; i < end; i++) {
				if (!strcmp(v_str->text, heap_get_string(page->values[i].i)->text))
					return i;
			}
		} else {
			for (int i = start; i < end; i++) {
				if (page->values[i].i == v.i)
					return i;
			}
		}
		return -1;
	}

	for (int i = start; i < end; i++) {
		stack_push(v);
		stack_push(page->values[i]);
		vm_call(compare_fno, -1);
		if (stack_pop().i)
			return i;
	}

	return -1;
}

void array_reverse(struct page *page)
{
	if (!page)
		return;

	for (int start = 0, end = page->nr_vars-1; start < end; start++, end--) {
		union vm_value tmp = page->values[start];
		page->values[start] = page->values[end];
		page->values[end] = tmp;
	}
}

/*
 * v14 delegate targets. A method delegate does not own its object: the
 * original adds an entry (0x6522c0 -> 0x652210) without touching the
 * object's reference count, records the delegate's heap index in a list
 * kept by the object (+0x2c) and retains only a lambda's environment. When
 * the object's last reference goes, its destructor runs and then every
 * delegate in that list drops the entries for the object (0x6813c0 ->
 * 0x681f70 -> 0x652970), releasing their environments. So a scene that
 * registers its own methods as event handlers is still destroyed when the
 * scene runner lets go of it, and its destructor erases its layer.
 *
 * Here the list is a table keyed by the object's slot. A delegate page is
 * entered when it is stored in a heap slot (heap_set_page/heap_alloc_page),
 * which every path that adds entries goes through. Entries may go stale
 * (the delegate was freed or no longer targets the object); they are
 * checked when used and pruned when a list grows.
 */
struct dg_target_list {
	int n, cap;
	int32_t dg[];
};
static struct hash_table *dg_targets;

static bool dg_target_is_struct(int obj)
{
	return obj > 1 && page_index_valid(obj) && heap[obj].page
		&& heap[obj].page->type == STRUCT_PAGE;
}

static bool dg_page_targets(int dg_slot, int obj)
{
	if (!page_index_valid(dg_slot) || !heap[dg_slot].page
			|| heap[dg_slot].page->type != DELEGATE_PAGE)
		return false;
	struct page *dg = heap[dg_slot].page;
	for (int i = 0; i + 2 < dg->nr_vars; i += 3) {
		if (dg->values[i].i == obj)
			return true;
	}
	return false;
}

static void dg_target_add(int obj, int dg_slot)
{
	if (!dg_targets)
		dg_targets = ht_create(4096);
	struct ht_slot *s = ht_put_int(dg_targets, obj, NULL);
	struct dg_target_list *l = s->value;
	if (l) {
		for (int i = 0; i < l->n; i++) {
			if (l->dg[i] == dg_slot)
				return;
		}
	}
	if (l && l->n == l->cap) {
		// prune delegates that were freed or no longer target obj
		int n = 0;
		for (int i = 0; i < l->n; i++) {
			if (dg_page_targets(l->dg[i], obj))
				l->dg[n++] = l->dg[i];
		}
		l->n = n;
	}
	if (!l || l->n == l->cap) {
		int cap = l ? l->cap * 2 : 4;
		l = xrealloc(l, sizeof(struct dg_target_list) + sizeof(int32_t) * cap);
		if (!s->value)
			l->n = 0;
		l->cap = cap;
		s->value = l;
	}
	l->dg[l->n++] = dg_slot;
}

void delegate_page_register(int slot)
{
	if (ain->version < 14 || slot <= 1 || (size_t)slot >= heap_size)
		return;
	struct page *dg = heap[slot].page;
	if (!dg || dg->type != DELEGATE_PAGE)
		return;
	for (int i = 0; i + 2 < dg->nr_vars; i += 3) {
		int obj = dg->values[i].i;
		if (dg_target_is_struct(obj))
			dg_target_add(obj, slot);
	}
}

static void delegate_remove_at(struct page *page, int index);

static void delegate_drop_entries(struct page *dg, int obj)
{
	// back to front, as 0x652970 does; each entry goes through the one
	// remove function (0x6529e9: vtable +0xc = 0x652330), so a call in
	// progress keeps its place here too
	for (int i = dg->nr_vars - 3; i >= 0; i -= 3) {
		// (releasing an environment can drop further entries)
		if (i + 2 >= dg->nr_vars || dg->values[i].i != obj)
			continue;
		delegate_remove_at(dg, i / 3);
	}
}

void delegate_target_freed(int obj)
{
	if (!dg_targets || ain->version < 14)
		return;
	struct dg_target_list *l = ht_get_int(dg_targets, obj, NULL);
	if (!l)
		return;
	ht_remove_int(dg_targets, obj);
	for (int i = 0; i < l->n; i++) {
		int dg_slot = l->dg[i];
		if (!page_index_valid(dg_slot) || !heap[dg_slot].page
				|| heap[dg_slot].page->type != DELEGATE_PAGE)
			continue;
		delegate_drop_entries(heap[dg_slot].page, obj);
	}
	free(l);
}

static void dg_target_list_free(void *value)
{
	free(value);
}

// The depth counters a restart (vm_reset) can leave above zero.
void page_reset_state(void)
{
	copy_depth = 0;
	copy_calls = 0;
	alloc_struct_depth = 0;
	destructor_depth = 0;
}

void delegate_targets_reset(void)
{
	if (!dg_targets)
		return;
	ht_foreach_value(dg_targets, dg_target_list_free);
	ht_free_int(dg_targets);
	dg_targets = NULL;
}

struct page *delegate_new_from_method(int obj, int fun)
{
	return delegate_new_from_method_env(obj, fun, 0);
}

struct page *delegate_new_from_method_env(int obj, int fun, int env)
{
	struct page *page = alloc_page(DELEGATE_PAGE, 0, 3);
	// v14: the object is not retained (see above); a lambda's
	// environment is.
	if (ain->version >= 14 && heap_index_valid(env))
		heap_ref(env);
	page->values[0].i = obj;
	page->values[1].i = fun;
	page->values[2].i = (ain->version >= 14) ? env : heap_get_seq(obj);
	return page;
}

bool delegate_contains(struct page *dst, int obj, int fun)
{
	if (!dst)
		return false;
	for (int i = 0; i < dst->nr_vars; i += 3) {
		if (dst->values[i].i == obj &&
		    dst->values[i+1].i == fun &&
		    (ain->version >= 14 || dst->values[i+2].i == heap_get_seq(obj)))
			return true;
	}
	return false;
}

static int delegate_find(struct page *page, int obj, int fun);

static bool delegate_trace_enabled(void)
{
	static int enabled = -1;
	if (enabled < 0)
		enabled = getenv("XSYS4_STAGE2_TRACE") != NULL;
	return enabled;
}

static struct page *delegate_append_env(struct page *dst, int obj, int fun, int env)
{
	if (!dst)
		return delegate_new_from_method_env(obj, fun, env);
	if (dst->type != DELEGATE_PAGE) {
		WARNING("delegate_append: not a delegate (type=%d), creating new", dst->type);
		return delegate_new_from_method_env(obj, fun, env);
	}
	if (ain->version >= 14) {
		// 0x652210: an entry that is already there is removed first
		// (0x65225b, the cursor and the limit follow) and the new one
		// goes to the end. The limit is not raised: an entry added
		// while the delegate is being called is not called this time.
		if (heap_index_valid(env))
			heap_ref(env);
		int index = delegate_find(dst, obj, fun);
		if (index >= 0) {
			// Trace: the order of the handlers changes (the entry
			// used to stay where it was).
			static unsigned traced;
			if (index * 3 + 3 != dst->nr_vars && delegate_trace_enabled() && traced++ < 30)
				WARNING("S2 delegate: entry %d of %d added again goes to the end (fun %d '%s')",
					index, dst->nr_vars / 3, fun,
					fun >= 0 && fun < ain->nr_functions ? display_game0(ain->functions[fun].name) : "?");
			delegate_remove_at(dst, index);
		}
	} else if (delegate_contains(dst, obj, fun)) {
		return dst;
	}

	dst = xrealloc(dst, sizeof(struct page) + sizeof(union vm_value) * (dst->nr_vars + 3));
	dst->values[dst->nr_vars+0].i = obj;
	dst->values[dst->nr_vars+1].i = fun;
	dst->values[dst->nr_vars+2].i = ain->version >= 14 ? env : heap_get_seq(obj);
	dst->nr_vars += 3;
	return dst;
}

struct page *delegate_append(struct page *dst, int obj, int fun)
{
	return delegate_append_env(dst, obj, fun, 0);
}

int delegate_numof(struct page *page)
{
	if (!page)
		return 0;
	if (page->type != DELEGATE_PAGE) {
		// v14: uninitialized delegate fields (slot=0) point to the
		// global page.  Treat non-delegate pages as empty delegates.
		return 0;
	}

	// v14 uses different object lifecycle management; the seq-based GC
	// incorrectly removes live handlers whose objects have ref=0 temporarily.
	if (ain->version >= 14)
		return page->nr_vars / 3;

	// garbage collection (pre-v14)
	for (int i = 0; i < page->nr_vars; i += 3) {
		if (heap_get_seq(page->values[i].i) != page->values[i+2].i) {
			for (int j = i+3; j < page->nr_vars; j += 3) {
				page->values[j-3].i = page->values[j+0].i;
				page->values[j-2].i = page->values[j+1].i;
				page->values[j-1].i = page->values[j+2].i;
			}
			page->nr_vars -= 3;
			i -= 3;
		}
	}
	return page->nr_vars / 3;
}

/*
 * v14: a delegate call in progress (DG_CALLBEGIN until DG_CALL finds no
 * entry). The original keeps two fields in the delegate object, the cursor
 * (+0x2c) and the limit (+0x30); here they are page->dg. They belong to the
 * delegate, not to the call: a nested call of the same delegate starts them
 * over, and the outer call ends with the inner one.
 *
 *   DG_CALLBEGIN (0x66daf3): cursor = 0, limit = number of entries.
 *   DG_CALL (0x66df92 -> 0x652a30): while cursor < limit, entry `cursor`
 *     is called and the cursor goes up by one.
 *   remove (0x652330, at 0x652394): an entry before the cursor takes the
 *     cursor down with it, so that the entry after it is not skipped; the
 *     limit goes down by one in any case.
 *   add (0x652210): removes the same entry first, then appends; the limit
 *     stays, so an entry added during the call is not called by it.
 *   clear (0x652620): both 0, which ends the call. DG_ASSIGN and Set clear
 *     first (0x66fc27, 0x6522a0); here they make a new page, which starts
 *     with both 0 as well.
 *   an object's entries dropped when it is freed (0x652970): the same
 *     remove function.
 *
 * parts::detail::CallErasingLayerEvent calls g_dgPartsErasingLayerEvent
 * while each CMessageWindow@OnErasingLayer that matches takes itself out of
 * it (EraseErasingLayerEvent, DG_MINUSA). With a cursor that stayed, the
 * window registered after a released one was skipped, never released, and
 * the next ADV scene wrote into a blank parts.
 *
 * Engines before v14 keep the index on the VM stack and none of the above.
 */
void delegate_call_begin(struct page *page)
{
	if (!page || page->type != DELEGATE_PAGE)
		return;
	page->dg.cursor = 0;
	page->dg.limit = page->nr_vars / 3;
}

bool delegate_call_next(struct page *page, int *obj_out, int *fun_out, int *env_out)
{
	if (!page)
		return false;
	if (page->type != DELEGATE_PAGE) {
		WARNING("delegate_call_next: not a delegate (type=%d)", page->type);
		return false;
	}
	int i = page->dg.cursor * 3;
	if (page->dg.cursor >= page->dg.limit || i < 0 || i + 2 >= page->nr_vars)
		return false;
	*obj_out = page->values[i].i;
	*fun_out = page->values[i+1].i;
	*env_out = page->values[i+2].i;
	page->dg.cursor++;
	return true;
}

static int delegate_find(struct page *page, int obj, int fun)
{
	for (int i = 0; i + 2 < page->nr_vars; i += 3) {
		if (page->values[i].i == obj && page->values[i+1].i == fun)
			return i / 3;
	}
	return -1;
}

/* v14: takes entry `index` out (0x652330). */
static void delegate_remove_at(struct page *page, int index)
{
	int env = page->values[index*3+2].i;
	// Trace: an entry that was already called goes while others are still
	// to come (by DG_MINUSA, Delegate.Erase or because its object was
	// freed); the entry after it used to be skipped.
	static unsigned traced;
	if (page->dg.cursor > index && page->dg.cursor < page->dg.limit
			&& delegate_trace_enabled() && traced++ < 40) {
		int fun = page->values[index*3+1].i;
		WARNING("S2 delegate: entry %d removed during a call (cursor %d, limit %d; fun %d '%s')",
			index, page->dg.cursor, page->dg.limit, fun,
			fun >= 0 && fun < ain->nr_functions ? display_game0(ain->functions[fun].name) : "?");
	}
	for (int j = index*3 + 3; j < page->nr_vars; j++)
		page->values[j-3] = page->values[j];
	page->nr_vars -= 3;
	if (index < page->dg.cursor)
		page->dg.cursor--;
	page->dg.limit--;
	heap_unref(env);
}

void delegate_erase(struct page *page, int obj, int fun)
{
	if (!page)
		return;
	if (page->type != DELEGATE_PAGE) {
		WARNING("delegate_erase: not a delegate (type=%d)", page->type);
		return;
	}
	if (ain->version >= 14) {
		int index = delegate_find(page, obj, fun);
		if (index >= 0)
			delegate_remove_at(page, index);
		return;
	}
	for (int i = 0; i < page->nr_vars; i += 3) {
		if (page->values[i].i == obj && page->values[i+1].i == fun) {
			for (int j = i+3; j < page->nr_vars; j += 3) {
				page->values[j-3].i = page->values[j+0].i;
				page->values[j-2].i = page->values[j+1].i;
				page->values[j-1].i = page->values[j+2].i;
			}
			page->nr_vars -= 3;
			break;
		}
	}
}

/*
 * v14: the delegate entries around a struct assignment (0x681820, the
 * struct object's vtable 0x811dbc +4). The members are assigned by the
 * caller; these are the steps before and after them:
 *   - before (0x68185f -> 0x681f70), after the early returns for a value
 *     that is no live struct or one of another member count: every entry
 *     for the target is dropped, as when it is freed
 *     (delegate_struct_assign_begin);
 *   - after, when every member was assigned (0x6818c8: the value's vtable
 *     +8, 0x6818f0; delegate_struct_assigned):
 *     (a) 0x681918..0x6819b1: each delegate in the value's list (copied
 *         into a set: once each, by slot) gets, for each entry for the
 *         value, an entry for the target with the same function and
 *         environment (0x6528f0);
 *     (b) 0x6819b6..0x6819dc: each delegate the target reaches (0x682080)
 *         gets the same and then loses its entries for the value
 *         (0x682330: 0x6528f0, then 0x652970);
 *     (c) 0x6819e3..0x681a09: each delegate the value reaches loses its
 *         entries for the target (0x6822d0: 0x652970).
 * So an object stored by value keeps the handlers bound to the value, its
 * own delegates' entries for the value point at it instead, and the
 * value's are as they were. The steps are taken one by one as natively;
 * what they do at the edges (an entry left twice across levels, a call of
 * the value's own delegate in progress losing the entries it gained) comes
 * with them.
 *
 * Natively the value handed to an assignment is a copy (A_REF), never the
 * target; here A_REF shares a struct, so the caller leaves a target that is
 * the value alone (it keeps its entries, as with the copy). */

#define DG_WALK_MAX_DEPTH 32

// The delegate page in slot while the slot holds the allocation seq names.
static struct page *dg_live(int slot, uint32_t seq)
{
	if (!page_index_valid(slot) || heap[slot].seq != seq || !heap[slot].page
	    || heap[slot].page->type != DELEGATE_PAGE)
		return NULL;
	return heap[slot].page;
}

static int dg_slot_compare(const void *a, const void *b)
{
	int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
	return x < y ? -1 : x > y;
}

// The delegates in obj's list, once each and by slot (the list copied into
// a std::set: 0x681f9a..0x681fc2, 0x681918..0x681945): a copy, as the
// steps below change the list. *n is their number; free() the result.
static int32_t *dg_targets_sorted(int obj, int *n)
{
	*n = 0;
	struct dg_target_list *l = dg_targets ? ht_get_int(dg_targets, obj, NULL) : NULL;
	if (!l || !l->n)
		return NULL;
	int32_t *v = xmalloc(sizeof(int32_t) * l->n);
	memcpy(v, l->dg, sizeof(int32_t) * l->n);
	qsort(v, l->n, sizeof(int32_t), dg_slot_compare);
	int k = 0;
	for (int i = 0; i < l->n; i++) {
		if (!k || v[k-1] != v[i])
			v[k++] = v[i];
	}
	*n = k;
	return v;
}

// 0x6528f0: each entry for src among the delegate's entries at the start
// (counted once, walked by index) gets an entry for dst with its function
// and environment, added as 0x652210 adds one (delegate_append_env: the
// environment retained, an equal entry taken out first, the new one at the
// end, the limit of a call in progress not raised), and the delegate goes
// into dst's list. The page is read again for each entry: adding can move
// it, and releasing an environment can change the delegate.
static void dg_copy_entries(int slot, int dst, int src)
{
	if (!page_index_valid(slot))
		return;
	uint32_t seq = heap[slot].seq;
	struct page *dg = dg_live(slot, seq);
	if (!dg)
		return;
	int n = dg->nr_vars / 3;
	for (int i = 0; i < n; i++) {
		dg = dg_live(slot, seq);
		if (!dg)
			return;
		if (i * 3 + 2 >= dg->nr_vars || dg->values[i*3].i != src)
			continue;
		int fun = dg->values[i*3+1].i, env = dg->values[i*3+2].i;
		heap[slot].page = delegate_append_env(dg, dst, fun, env);
		if (dg_target_is_struct(dst))
			dg_target_add(dst, slot);
	}
}

// 0x652970: the delegate's entries for obj go, back to front, each through
// the one remove function (as delegate_drop_entries; the page read again).
static void dg_drop_slot_entries(int slot, int obj)
{
	if (!page_index_valid(slot))
		return;
	uint32_t seq = heap[slot].seq;
	struct page *dg = dg_live(slot, seq);
	if (!dg)
		return;
	for (int i = dg->nr_vars / 3 - 1; i >= 0; i--) {
		dg = dg_live(slot, seq);
		if (!dg)
			return;
		if (i * 3 + 2 >= dg->nr_vars || dg->values[i*3].i != obj)
			continue;
		delegate_remove_at(dg, i);
	}
}

typedef void (*dg_walk_fn)(int slot, int dst, int src);

static void dg_walk_struct(int obj, dg_walk_fn fn, int dst, int src, int depth);

// 0x682080 for a value of type t: a delegate is handed to fn (type 63), a struct
// is walked member by member (13), an array whose innermost element type is a
// delegate element by element (79; 0x653530 goes through array levels only: a
// wrap goes to 0x653660, which makes it a reference type code, wrap<delegate>
// 0x43, so an array of wraps is not walked). Nothing else: not the structs of an
// array of structs, nor what a wrap, a reference, an interface or an option
// holds. Natively a member always has its object; here -1 (or a page of another
// kind) is the default object, which holds no entry, and is passed over.
static void dg_walk_value(const struct ain_type *t, int v, dg_walk_fn fn, int dst, int src, int depth)
{
	if (depth > DG_WALK_MAX_DEPTH || v <= 1 || !page_index_valid(v) || !heap[v].page)
		return;
	struct page *p = heap[v].page;
	switch (t->data) {
	case AIN_STRUCT:
		if (p->type == STRUCT_PAGE)
			dg_walk_struct(v, fn, dst, src, depth + 1);
		break;
	case AIN_DELEGATE:
		if (p->type == DELEGATE_PAGE)
			fn(v, dst, src);
		break;
	case AIN_ARRAY: {
		const struct ain_type *e = t->array_type;
		while (e && (e->data == AIN_ARRAY || e->data == AIN_REF_ARRAY))
			e = e->array_type;
		if (!e || e->data != AIN_DELEGATE || p->type != ARRAY_PAGE)
			break;
		uint32_t seq = heap[v].seq;
		for (int i = 0; ; i++) {
			p = page_index_valid(v) && heap[v].seq == seq ? heap[v].page : NULL;
			if (!p || p->type != ARRAY_PAGE || i >= p->nr_vars)
				break;
			dg_walk_value(t->array_type, p->values[i].i, fn, dst, src, depth + 1);
		}
		break;
	}
	default:
		break;
	}
}

// 0x682080 for a struct: its members by the struct's declaration (the
// object's own descriptor, 0x6821b3..), the page read again for each.
static void dg_walk_struct(int obj, dg_walk_fn fn, int dst, int src, int depth)
{
	if (!dg_target_is_struct(obj))
		return;
	uint32_t seq = heap[obj].seq;
	int no = heap[obj].page->index;
	if (no < 0 || no >= ain->nr_structures)
		return;
	struct ain_struct *s = &ain->structures[no];
	for (int m = 0; m < s->nr_members; m++) {
		struct page *p = page_index_valid(obj) && heap[obj].seq == seq ? heap[obj].page : NULL;
		if (!p || p->type != STRUCT_PAGE || m >= p->nr_vars)
			return;
		dg_walk_value(&s->members[m].type, p->values[m].i, fn, dst, src, depth);
	}
}

// 0x682330 (b): the target's own delegate points at the target instead.
static void dg_walk_retarget(int slot, int dst, int src)
{
	dg_copy_entries(slot, dst, src);
	dg_drop_slot_entries(slot, src);
}

// 0x6822d0 (c): the value's own delegate loses what (a) gave it.
static void dg_walk_untarget(int slot, int dst, int src)
{
	dg_drop_slot_entries(slot, dst);
}

// Before a struct value is assigned into the existing object dst
// (0x681f70): every entry for dst goes. Not needed for an object made for
// the assignment, which nothing points at.
void delegate_struct_assign_begin(int dst)
{
	if (ain->version < 14 || !dg_target_is_struct(dst))
		return;
	int n;
	int32_t *v = dg_targets_sorted(dst, &n);
	for (int i = 0; i < n; i++)
		dg_drop_slot_entries(v[i], dst);
	free(v);
}

// After the struct value in slot src was assigned into dst, every member
// (0x6818f0): steps (a), (b) and (c) above.
void delegate_struct_assigned(int dst, int src)
{
	if (ain->version < 14 || dst == src || !dg_target_is_struct(dst) || !dg_target_is_struct(src))
		return;
	int n;
	int32_t *v = dg_targets_sorted(src, &n);
	for (int i = 0; i < n; i++)
		dg_copy_entries(v[i], dst, src);
	free(v);
	dg_walk_struct(dst, dg_walk_retarget, dst, src, 0);
	dg_walk_struct(src, dg_walk_untarget, dst, src, 0);
}

struct page *delegate_plusa(struct page *dst, struct page *add)
{
	if (!add)
		return dst;
	if ((dst && dst->type != DELEGATE_PAGE) || add->type != DELEGATE_PAGE) {
		WARNING("delegate_plusa: not a delegate");
		return dst;
	}

	// v14: 0x652710 removes the entries of `add` from dst (0x652830) and
	// appends them, which is what appending them one by one does. Adding
	// a delegate to itself changes nothing here.
	if (ain->version >= 14 && dst == add)
		return dst;
	for (int i = 0; i < add->nr_vars; i += 3) {
		if (ain->version >= 14 || heap_get_seq(add->values[i].i) == add->values[i+2].i)
			dst = delegate_append_env(dst, add->values[i].i, add->values[i+1].i,
					ain->version >= 14 ? add->values[i+2].i : 0);
	}
	return dst;
}

struct page *delegate_minusa(struct page *dst, struct page *minus)
{
	if (!dst)
		return NULL;
	if (!minus)
		return dst;
	if (dst->type != DELEGATE_PAGE || minus->type != DELEGATE_PAGE) {
		WARNING("delegate_minusa: not a delegate");
		return dst;
	}

	for (int i = 0; i < minus->nr_vars; i += 3) {
		if (ain->version >= 14 || heap_get_seq(minus->values[i].i) == minus->values[i+2].i)
			delegate_erase(dst, minus->values[i].i, minus->values[i+1].i);
	}

	return dst;
}

struct page *delegate_clear(struct page *page)
{
	if (!page)
		return NULL;
	if (page->type != DELEGATE_PAGE) {
		WARNING("delegate_clear: not a delegate (type=%d nr_vars=%d), returning NULL",
			page->type, page->nr_vars);
		return NULL;
	}
	if (ain->version >= 14) {
		int count = page->nr_vars;
		union vm_value *old = count ? xmalloc(sizeof(*old) * count) : NULL;
		if (count) memcpy(old, page->values, sizeof(*old) * count);
		page->index = 0;
		page->nr_vars = 0;
		// a call in progress ends (0x6526d4, 0x6526db)
		page->dg.cursor = page->dg.limit = 0;
		for (int i = 0; i + 2 < count; i += 3)
			heap_unref(old[i+2].i);
		free(old);
		return page;
	}
	for (int i = 0; i < page->nr_vars; i += 3) {
		page->values[i].i = -1;
		page->values[i+1].i = -1;
		page->values[i+2].i = 0;
	}
	page->index = 0;
	page->nr_vars = 0;
	return page;
}

bool delegate_get(struct page *page, int i, int *obj_out, int *fun_out)
{
	if (!page)
		return false;
	if (page->type != DELEGATE_PAGE) {
		WARNING("delegate_get: not a delegate (type=%d)", page->type);
		return false;
	}
	if (ain->version >= 14) {
		// v14: skip seq-based GC, just return the i-th handler directly
		if (i*3 < page->nr_vars) {
			*obj_out = page->values[i*3].i;
			*fun_out = page->values[i*3+1].i;
			return true;
		}
		return false;
	}
	while (i*3 < page->nr_vars) {
		if (heap_get_seq(page->values[i*3].i) == page->values[i*3+2].i) {
			*obj_out = page->values[i*3].i;
			*fun_out = page->values[i*3+1].i;
			return true;
		}
		for (int j = (i + 1) * 3; j < page->nr_vars; j += 3) {
			page->values[j-3].i = page->values[j+0].i;
			page->values[j-2].i = page->values[j+1].i;
			page->values[j-1].i = page->values[j+2].i;
		}
		page->nr_vars -= 3;
	}
	return false;
}
