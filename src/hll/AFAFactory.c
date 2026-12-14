/* Copyright (C) 2026 kichikuou <KichikuouChrome@gmail.com>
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

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "system4.h"
#include "system4/ain.h"
#include "system4/string.h"
#include "system4/utfsjis.h"
#include "asset_manager.h"
#include "vm.h"
#include "vm/heap.h"
#include "vm/page.h"
#include "hll.h"

/*
 * The archive types of the scripts (AFL_AFA_*_Add): 2 CG, 3 Flat, 5 Sound,
 * 8 3D. The sound type is the archive with the music and the sound effects
 * (<game>Sound.afa, or <game>WA.afa); the 3D type has no archive here.
 * An int, so that -1 (no archive) stays negative.
 */
static int get_asset_type(int type)
{
	switch (type) {
	case 2: return ASSET_CG;
	case 3: return ASSET_FLAT;
	case 5: return ASSET_SOUND;
	default: return -1;
	}
}

HLL_WARN_UNIMPLEMENTED(false, bool, AFAFactory, IsExistArchive, struct string *ArchiveName);

bool AFAFactory_LoadArchive(int type, struct string *archive_name)
{
	int t = get_asset_type(type);
	if (t < 0) {
		WARNING("Unknown asset type: %d", type);
		return false;
	}
	return asset_manager_load_archive(t, archive_name->text);
}

/*
 * GetSearchTitleList, GetPrefixSearchTitleList and GetSuffixSearchTitleList
 * (int Type, string Name, wrap<array<string>> List): the titles of the
 * members of the archives open for Type that contain Name, start with it or
 * end with it. A title is a member's name without its extension (the
 * scripts look a sound up by such a name, e.g. Music@Exists with a prefix
 * search). Characters are compared as the string functions read them (the
 * game's encoding: a lead byte and its trail byte are one character), ASCII
 * letters without case and '/' as a backslash, as a lookup by name does. An empty
 * Name matches every title (the debug lists ask for all titles with an
 * empty search).
 *
 * The scripts pass a local array that X_A_INIT 0 has just made; the titles
 * replace its elements, in archive order (the newest archive first). The
 * list is empty for a type without an archive and for one that is not open.
 * An argument that is not a one-dimensional string array is left alone.
 */
enum afa_search { AFA_SEARCH_CONTAINS, AFA_SEARCH_PREFIX, AFA_SEARCH_SUFFIX };

static int afa_char_len(const char *s)
{
	uint8_t c = (uint8_t)s[0];
	bool lead = sys4_get_string_charset() == SYS4_CHARSET_GBK ? GBK_LEAD(c) : SJIS_2BYTE(c);
	return lead && s[1] ? 2 : 1;
}

static char afa_fold(char c)
{
	if (c >= 'a' && c <= 'z')
		return c - ('a' - 'A');
	if (c == '/')
		return '\\';
	return c;
}

// Whether title[pos..] starts with needle (pos is a character boundary);
// *end is where the match ends in title.
static bool afa_match_at(const char *title, int len, int pos, const char *needle, int *end)
{
	int t = pos, n = 0;
	while (needle[n]) {
		if (t >= len)
			return false;
		int tl = afa_char_len(title + t);
		int nl = afa_char_len(needle + n);
		if (tl != nl || t + tl > len)
			return false;
		if (tl == 2) {
			if (title[t] != needle[n] || title[t+1] != needle[n+1])
				return false;
		} else if (afa_fold(title[t]) != afa_fold(needle[n])) {
			return false;
		}
		t += tl;
		n += nl;
	}
	*end = t;
	return true;
}

static bool afa_title_matches(const char *title, int len, const char *needle, enum afa_search how)
{
	int end;
	if (how == AFA_SEARCH_PREFIX)
		return afa_match_at(title, len, 0, needle, &end);
	for (int pos = 0; pos <= len; pos += pos < len ? afa_char_len(title + pos) : 1) {
		if (!afa_match_at(title, len, pos, needle, &end))
			continue;
		if (how == AFA_SEARCH_CONTAINS || end == len)
			return true;
	}
	return false;
}

struct afa_search_state {
	const char *needle;
	enum afa_search how;
	struct string **titles;
	int nr_titles;
};

static void afa_search_member(struct string *name, void *user)
{
	struct afa_search_state *st = user;
	const char *dot = strrchr(name->text, '.');
	int len = dot ? (int)(dot - name->text) : name->size;
	if (!afa_title_matches(name->text, len, st->needle, st->how))
		return;
	st->titles = xrealloc_array(st->titles, st->nr_titles, st->nr_titles + 1, sizeof(struct string *));
	st->titles[st->nr_titles++] = make_string(name->text, len);
}

// The caller's array (the slot it passes for the wrap); its page or NULL.
static bool afa_list_array(int slot, struct page **array)
{
	if (slot <= 0 || !heap_index_valid(slot) || heap[slot].type != VM_PAGE)
		return false;
	struct page *page = heap[slot].page;
	*array = page;
	if (!page)
		return true;
	if (page->type != ARRAY_PAGE || page->array.rank > 1)
		return false;
	if (page->a_type == AIN_ARRAY_STRING || page->a_type == AIN_REF_ARRAY_STRING)
		return true;
	return (page->a_type == AIN_ARRAY || page->a_type == AIN_REF_ARRAY) && page->nr_vars == 0;
}

static void afa_search(int type, struct string *name, int list_slot, enum afa_search how)
{
	struct page *old;
	if (!afa_list_array(list_slot, &old))
		return;

	struct afa_search_state st = { .needle = name ? name->text : "", .how = how };
	int t = get_asset_type(type);
	if (t < 0) {
		static int warned;
		if (!warned++)
			WARNING("AFAFactory: search in unknown archive type %d", type);
	} else {
		asset_for_each_name(t, afa_search_member, &st);
	}

	bool typed = old && (old->a_type == AIN_ARRAY_STRING || old->a_type == AIN_REF_ARRAY_STRING);
	// The new strings are unreachable until the page is installed.
	heap_gc_inhibit();
	struct page *page = alloc_page(ARRAY_PAGE, typed ? old->a_type : AIN_ARRAY_STRING, st.nr_titles);
	page->array.struct_type = typed ? old->array.struct_type : -1;
	page->array.rank = 1;
	for (int i = 0; i < st.nr_titles; i++)
		page->values[i].i = heap_alloc_string(st.titles[i]);
	heap_set_page(list_slot, page);
	heap_gc_allow();
	if (old) {
		delete_page_vars(old);
		free_page(old);
	}
	free(st.titles);
}

static void AFAFactory_GetSearchTitleList(int type, struct string *name, int list_slot)
{
	afa_search(type, name, list_slot, AFA_SEARCH_CONTAINS);
}

static void AFAFactory_GetPrefixSearchTitleList(int type, struct string *name, int list_slot)
{
	afa_search(type, name, list_slot, AFA_SEARCH_PREFIX);
}

static void AFAFactory_GetSuffixSearchTitleList(int type, struct string *name, int list_slot)
{
	afa_search(type, name, list_slot, AFA_SEARCH_SUFFIX);
}

//int AFAFactory_GetCountOfData(int Type);
//void AFAFactory_GetTitleByIndex(int Type, int Index, struct string **Name);
//int AFAFactory_SearchTitle(int Type, struct string *Name);
//int AFAFactory_PrefixSearchTitle(int Type, struct string *Name);
//int AFAFactory_SuffixSearchTitle(int Type, struct string *Name);
//int AFAFactory_GetCountOfSearchData(int Type);
//void AFAFactory_GetSearchTitleByIndex(int Type, int Index, struct string **Name);

HLL_LIBRARY(AFAFactory,
	    HLL_EXPORT(IsExistArchive, AFAFactory_IsExistArchive),
	    HLL_EXPORT(LoadArchive, AFAFactory_LoadArchive),
	    HLL_TODO_EXPORT(GetCountOfData, AFAFactory_GetCountOfData),
	    HLL_TODO_EXPORT(GetTitleByIndex, AFAFactory_GetTitleByIndex),
	    HLL_TODO_EXPORT(SearchTitle, AFAFactory_SearchTitle),
	    HLL_TODO_EXPORT(PrefixSearchTitle, AFAFactory_PrefixSearchTitle),
	    HLL_TODO_EXPORT(SuffixSearchTitle, AFAFactory_SuffixSearchTitle),
	    HLL_TODO_EXPORT(GetCountOfSearchData, AFAFactory_GetCountOfSearchData),
	    HLL_TODO_EXPORT(GetSearchTitleByIndex, AFAFactory_GetSearchTitleByIndex),
	    HLL_EXPORT(GetSearchTitleList, AFAFactory_GetSearchTitleList),
	    HLL_EXPORT(GetPrefixSearchTitleList, AFAFactory_GetPrefixSearchTitleList),
	    HLL_EXPORT(GetSuffixSearchTitleList, AFAFactory_GetSuffixSearchTitleList)
	    );
