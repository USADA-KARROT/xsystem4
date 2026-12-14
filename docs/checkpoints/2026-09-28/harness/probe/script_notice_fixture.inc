/*
 * script-notice: what the script tells the player with system.Error and
 * system.MsgBox (headless).
 *
 * The script calls them where something failed (a save that could not be
 * written, data that could not be restored) and goes on in every place.
 * The port logs each one and shows the text in a box with one button
 * (vm_tell in vm.c): system.Error once for a text in a run, system.MsgBox
 * up to three times for a text, the third box with a line saying that the
 * same message will only be logged. Nobody is shown a box with
 * XSYS4_AUTO_MSGBOX set or without a window.
 *
 * The probe has no window. Where a scenario wants a box, the engine's
 * stand-in for SDL_ShowMessageBox (vm_ask_test.show) prints what it is
 * given and answers OK. The probe replaces system.Error for every other
 * mode; the engine's own function is kept by the probe before that
 * (probe_real_system_error) and called here directly. system.MsgBox is
 * called through the ffi as well.
 *
 * SN1 Error: one box with the text converted from the game's encoding,
 *     the game's name as the caption, one OK button for Return and Escape,
 *     the error icon; the text is logged and returned
 * SN2 Error: the same text again is logged and not shown; another text is
 *     shown; twelve in a row are twelve lines, none suppressed
 * SN3 MsgBox: the first three of a text are shown, the third with the note,
 *     the fourth only logged; the information icon; another text is shown
 *     again; through the ffi too
 * SN4 MsgBox: eight in a row (a save refused eight times) are eight lines
 * SN5 XSYS4_AUTO_MSGBOX (ok or cancel) and no window: nothing shown, logged
 * SN6 XSYS4_INPUT_TRACE: one line when a box opens and one when it closes,
 *     with the kind and without the text; none when it is off or when no box
 *     is shown
 * SN7 the note and the button in the user's language
 * SN8 a box that cannot be shown: logged, the script goes on
 */

typedef struct string *(*sn_fn)(struct string *);

static sn_fn sn_error(void)
{
	return (sn_fn)probe_real_system_error;
}

static sn_fn sn_msgbox(void)
{
	extern struct static_library lib_system;
	for (int i = 0; lib_system.functions[i].name; i++) {
		if (!strcmp(lib_system.functions[i].name, "MsgBox"))
			return (sn_fn)lib_system.functions[i].fun;
	}
	return NULL;
}

/* The box's stand-in: what it is given, then OK (or no box). */
static bool sn_box_fails;
static int sn_box(const SDL_MessageBoxData *box, int *button)
{
	printf("BOX flags=%u title=[%s] text=[%s] buttons=%d", (unsigned)box->flags, box->title, box->message,
	       box->numbuttons);
	for (int i = 0; i < box->numbuttons; i++)
		printf(" [%s]=%d/%u", box->buttons[i].text, box->buttons[i].buttonid, (unsigned)box->buttons[i].flags);
	printf("\n");
	fflush(stdout);
	if (sn_box_fails) {
		SDL_SetError("the probe shows no box");
		return -1;
	}
	*button = box->buttons[0].buttonid;
	return 0;
}

/* The next scenario: whether it has the box, its XSYS4_AUTO_MSGBOX and
 * XSYS4_INPUT_TRACE (NULL: unset), its language. */
static bool sn_with_box;
static const char *sn_auto, *sn_trace, *sn_language, *sn_country;

static bool sn_setup(void)
{
	struct ce_ask_test *test = ce_test();
	if (!test) {
		printf("  FAIL: NO SYMBOL vm_ask_test\n");
		return false;
	}
	if (sn_auto)
		setenv("XSYS4_AUTO_MSGBOX", sn_auto, 1);
	else
		unsetenv("XSYS4_AUTO_MSGBOX");
	if (sn_trace)
		setenv("XSYS4_INPUT_TRACE", sn_trace, 1);
	else
		unsetenv("XSYS4_INPUT_TRACE");
	test->language = sn_language ? sn_language : "en";
	test->country = sn_country;
	test->show = sn_with_box ? sn_box : NULL;
	if (SDL_Init(SDL_INIT_EVENTS)) {
		printf("  FAIL: SDL_Init: %s\n", SDL_GetError());
		return false;
	}
	config.game_name = strdup("probe game");
	if (!sn_error() || !sn_msgbox()) {
		printf("  FAIL: no system.Error or system.MsgBox\n");
		return false;
	}
	return true;
}

/* Calls fn with text and checks that the text comes back. */
static void sn_call(sn_fn fn, const char *text)
{
	struct string *s = make_string(text, strlen(text));
	struct string *r = fn(s);
	if (r != s)
		printf("  FAIL: the text did not come back\n");
	else
		free_string(r);
	free_string(s);
	printf("CALLED\n");
}

/* --- the scenarios (each in a child) --- */
static void sn_error_once(void)
{
	if (!sn_setup())
		return;
	sn_call(sn_error(), ce_text());
}

static void sn_error_repeat(void)
{
	if (!sn_setup())
		return;
	sn_call(sn_error(), "probe error A");
	sn_call(sn_error(), "probe error A");
	sn_call(sn_error(), "probe error B");
	for (int i = 0; i < 12; i++)
		sn_call(sn_error(), "probe error C");
}

static void sn_msgbox_four(void)
{
	if (!sn_setup())
		return;
	for (int i = 0; i < 4; i++)
		sn_call(sn_msgbox(), ce_text());
	sn_call(sn_msgbox(), "probe message B");
}

static void sn_msgbox_ffi(void)
{
	if (!sn_setup())
		return;
	int s = cf_str_slot("probe message ffi");
	int r = bu_call("system", "MsgBox", 1, 0, 1, (union vm_value[]){ BU_I(s) }).i;
	printf("RETURNED=[%s]\n", r > 0 && heap[r].s ? heap[r].s->text : "?");
	if (r > 0)
		heap_unref(r);
	heap_unref(s);
}

static void sn_msgbox_eight(void)
{
	if (!sn_setup())
		return;
	for (int i = 0; i < 8; i++)
		sn_call(sn_msgbox(), "probe save 5079 failed");
}

static void sn_both(void)
{
	if (!sn_setup())
		return;
	sn_call(sn_error(), "probe error D");
	sn_call(sn_msgbox(), "probe message D");
}

/* --- the cases --- */
#define SN_ERROR_BOX "BOX flags=16 title=[probe game] text=[" CE_TEXT_UTF8 "\nline two] buttons=1 [OK]=1/3\n"
#define SN_NOTE_EN "\n\nThe same message will only be written to the log from now on."

static void sn_scenario(const char *what, void (*fn)(void), bool box, const char *env)
{
	sn_with_box = box;
	sn_auto = env;
	ce_expect(what, fn, CE_ALIVE);
	sn_with_box = false;
	sn_auto = NULL;
}

static void sn1(void)
{
	sn_scenario("Error once", sn_error_once, true, NULL);
	CE_CHECK(ce_count("BOX ") == 1, "Error: %d boxes, want 1", ce_count("BOX "));
	CE_CHECK(strstr(ce_out, SN_ERROR_BOX), "Error: the box was not given what it should show");
	CE_CHECK(strstr(ce_out, "Message box shown: " CE_TEXT_UTF8 " line two"), "Error: the shown box was not logged");
	CE_CHECK(ce_count("system.Error: ") == 1, "Error: %d log lines, want 1", ce_count("system.Error: "));
	CE_CHECK(ce_count("CALLED") == 1, "Error: the script did not go on");
	printf("  SN1 Error: one box with the converted text, one OK button, the error icon\n");
}

static void sn2(void)
{
	sn_scenario("Error repeated", sn_error_repeat, true, NULL);
	CE_CHECK(ce_count("BOX ") == 3, "Error repeated: %d boxes, want 3 (A, B, C)", ce_count("BOX "));
	CE_CHECK(ce_count("text=[probe error A]") == 1, "Error repeated: A shown %d times, want 1",
		 ce_count("text=[probe error A]"));
	CE_CHECK(ce_count("text=[probe error B]") == 1 && ce_count("text=[probe error C]") == 1,
		 "Error repeated: B or C not shown once");
	CE_CHECK(ce_count("system.Error: probe error A") == 2, "Error repeated: A logged %d times, want 2",
		 ce_count("system.Error: probe error A"));
	CE_CHECK(ce_count("system.Error: probe error C") == 12, "Error repeated: C logged %d times, want 12",
		 ce_count("system.Error: probe error C"));
	CE_CHECK(!strstr(ce_out, "suppress") && !strstr(ce_out, "further ones"), "Error repeated: something was suppressed");
	CE_CHECK(ce_count("CALLED") == 15, "Error repeated: %d calls returned, want 15", ce_count("CALLED"));
	printf("  SN2 Error: the same text once, another text again, every one logged\n");
}

static void sn3(void)
{
	sn_scenario("MsgBox four times", sn_msgbox_four, true, NULL);
	CE_CHECK(ce_count("BOX ") == 4, "MsgBox: %d boxes, want 4 (three of one text, one of another)", ce_count("BOX "));
	CE_CHECK(ce_count("BOX flags=64 title=[probe game] text=[" CE_TEXT_UTF8 "\nline two] buttons=1 [OK]=1/3\n") == 2,
		 "MsgBox: the first two boxes are not the text alone with the information icon");
	CE_CHECK(ce_count("BOX flags=64 title=[probe game] text=[" CE_TEXT_UTF8 "\nline two" SN_NOTE_EN "] buttons=1 [OK]=1/3\n") == 1,
		 "MsgBox: the third box does not have the note");
	CE_CHECK(ce_count("text=[probe message B] buttons=1") == 1, "MsgBox: another text was not shown");
	CE_CHECK(ce_count("system.MsgBox: ") == 5, "MsgBox: %d log lines, want 5", ce_count("system.MsgBox: "));
	CE_CHECK(ce_count("CALLED") == 5, "MsgBox: %d calls returned, want 5", ce_count("CALLED"));
	sn_scenario("MsgBox through the ffi", sn_msgbox_ffi, true, NULL);
	CE_CHECK(ce_count("BOX ") == 1 && strstr(ce_out, "text=[probe message ffi]"), "MsgBox through the ffi: not shown");
	CE_CHECK(strstr(ce_out, "RETURNED=[probe message ffi]"), "MsgBox through the ffi: the text was not returned");
	printf("  SN3 MsgBox: three boxes for a text, the third with the note, then only the log\n");
}

static void sn4(void)
{
	sn_scenario("MsgBox eight times", sn_msgbox_eight, true, NULL);
	CE_CHECK(ce_count("system.MsgBox: probe save 5079 failed") == 8, "MsgBox eight times: %d log lines, want 8",
		 ce_count("system.MsgBox: probe save 5079 failed"));
	CE_CHECK(ce_count("BOX ") == 3, "MsgBox eight times: %d boxes, want 3", ce_count("BOX "));
	CE_CHECK(ce_count("CALLED") == 8, "MsgBox eight times: the script did not go on");
	printf("  SN4 MsgBox: eight in a row are eight log lines\n");
}

static void sn5(void)
{
	static const char *envs[] = { "ok", "cancel" };
	for (unsigned i = 0; i < 2; i++) {
		char what[64];
		snprintf(what, sizeof what, "XSYS4_AUTO_MSGBOX=%s", envs[i]);
		sn_scenario(what, sn_both, true, envs[i]);
		CE_CHECK(ce_count("BOX ") == 0, "%s: a box was shown", what);
		CE_CHECK(ce_count("Message box not shown (XSYS4_AUTO_MSGBOX): ") == 2, "%s: not logged as not shown", what);
		CE_CHECK(strstr(ce_out, "system.Error: probe error D") && strstr(ce_out, "system.MsgBox: probe message D"),
			 "%s: the texts were not logged", what);
		CE_CHECK(ce_count("CALLED") == 2, "%s: the script did not go on", what);
	}
	sn_scenario("no window", sn_both, false, NULL);
	CE_CHECK(ce_count("BOX ") == 0, "no window: a box was shown");
	CE_CHECK(ce_count("Message box not shown (no window): ") == 2, "no window: not logged as not shown");
	CE_CHECK(ce_count("CALLED") == 2, "no window: the script did not go on");
	printf("  SN5 XSYS4_AUTO_MSGBOX and no window: only the log\n");
}

static void sn6(void)
{
	sn_trace = "1";
	sn_scenario("trace on", sn_both, true, NULL);
	CE_CHECK(ce_count("S2 box ms=") == 4, "trace on: %d S2 box lines, want 4", ce_count("S2 box ms="));
	CE_CHECK(ce_count(" kind=error event=shown") == 1 && ce_count(" kind=error event=closed") == 1
		 && ce_count(" kind=msgbox event=shown") == 1 && ce_count(" kind=msgbox event=closed") == 1,
		 "trace on: the lines are not one shown and one closed for each kind");
	{
		const char *p = strstr(ce_out, "S2 box ms=");
		const char *e = p ? strchr(p, '\n') : NULL;
		CE_CHECK(p && e && !memmem(p, e - p, "probe", 5), "trace on: the S2 line has the text");
	}
	sn_scenario("trace on, no box", sn_both, true, "ok");
	CE_CHECK(ce_count("S2 box") == 0, "trace on, no box: S2 box lines were written");
	sn_trace = NULL;
	sn_scenario("trace off", sn_both, true, NULL);
	CE_CHECK(ce_count("BOX ") == 2 && ce_count("S2 box") == 0, "trace off: S2 box lines were written");
	printf("  SN6 XSYS4_INPUT_TRACE: one line when the box opens and one when it closes\n");
}

static void sn7(void)
{
	sn_language = "zh";
	sn_country = "TW";
	sn_scenario("MsgBox in zh TW", sn_msgbox_four, true, NULL);
	/* 確定; 同樣的訊息之後只寫進紀錄。 */
	CE_CHECK(ce_count(" [\xe7\xa2\xba\xe5\xae\x9a]=1/3") == 4, "zh TW: the button is not in Chinese");
	CE_CHECK(strstr(ce_out, "line two\n\n\xe5\x90\x8c\xe6\xa8\xa3\xe7\x9a\x84\xe8\xa8\x8a\xe6\x81\xaf\xe4\xb9\x8b"
			 "\xe5\xbe\x8c\xe5\x8f\xaa\xe5\xaf\xab\xe9\x80\xb2\xe7\xb4\x80\xe9\x8c\x84\xe3\x80\x82]"),
		 "zh TW: the note is not in Chinese");
	sn_language = "ja";
	sn_country = "JP";
	sn_scenario("MsgBox in ja", sn_msgbox_four, true, NULL);
	CE_CHECK(ce_count(" [OK]=1/3") == 4 && !strstr(ce_out, SN_NOTE_EN), "ja: the note is the English one");
	sn_language = sn_country = NULL;
	printf("  SN7 the note and the button in the user's language\n");
}

static void sn8(void)
{
	sn_box_fails = true;
	sn_scenario("a box that cannot be shown", sn_both, true, NULL);
	sn_box_fails = false;
	CE_CHECK(ce_count("BOX ") == 2, "cannot be shown: %d tries, want 2", ce_count("BOX "));
	CE_CHECK(ce_count("could not be shown (the probe shows no box)") == 2, "cannot be shown: not logged");
	CE_CHECK(ce_count("CALLED") == 2, "cannot be shown: the script did not go on");
	printf("  SN8 a box that cannot be shown is logged and the script goes on\n");
}

static int test_script_notice(void)
{
	void (*cases[])(void) = { sn1, sn2, sn3, sn4, sn5, sn6, sn7, sn8 };
	const char *names[] = { "SN1", "SN2", "SN3", "SN4", "SN5", "SN6", "SN7", "SN8" };
	int failed = 0;
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		ce_failures = 0;
		cases[i]();
		printf("%s %s\n", names[i], ce_failures ? "FAIL" : "ok");
		failed += ce_failures != 0;
	}
	printf("SCRIPT-NOTICE %s: %d of %zu cases failed\n", failed ? "FAIL" : "PASS", failed,
	       sizeof(cases) / sizeof(cases[0]));
	return failed ? 1 : 0;
}
