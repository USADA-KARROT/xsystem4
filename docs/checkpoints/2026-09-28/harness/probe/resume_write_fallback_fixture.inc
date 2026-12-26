/* resume-write-fallback: where an engine image is written. Include after
 * resume_unreadable_fixture.inc (it uses its helpers).
 *
 * An image is written to a temporary file next to it and put in its place
 * when it is complete (the port's own handling). When the temporary file may
 * not be made (no permission), it is written in place, as before that, and
 * the log says so; when it cannot be made for another reason, the save fails
 * and the file is left as it was:
 *   RWF1  rsm, a save folder that cannot be written to with the file in it
 *         that can: the save is reported written, the file has the new image
 *         (it is read back and has the string only the second image has),
 *         no temporary file, the log says it was written in place;
 *   RWF2  the same in json;
 *   RWF3  rsm, a folder with the temporary file's name in the way: the save
 *         is reported failed, the file is the first image, nothing in the
 *         log about writing in place, the folder is left;
 *   RWF4  rsm, a folder that can be written to: written through the
 *         temporary file as before, nothing in the log about writing in
 *         place, no temporary file left.
 * Each save and read runs in a further process with its output in a file
 * (ru_elsewhere).
 */

#define RWF_SECOND "another string, so that the second image differs"

static bool rwf_ok;

static void rwf_save(void) { printf("RWF saved=%d\n", ri_save("rwf.dat")); }
static void rwf_save_locked(void)
{
	chmod(sp_dir, 0500);
	bool ok = ri_save("rwf.dat");
	chmod(sp_dir, 0700);
	printf("RWF saved=%d\n", ok);
}

/* The image in the file, read: whether a live string slot has RWF_SECOND. */
static void rwf_read_back(void)
{
	bool loaded = vm_load_image(RU_KEY, "rwf.dat");
	bool second = false;
	for (size_t i = 0; loaded && i < heap_size; i++)
		second |= HEAP_REF(i) > 0 && heap[i].type == VM_STRING && heap[i].s && !strcmp(heap[i].s->text, RWF_SECOND);
	printf("RWF read back: %s, %s\n", loaded ? "loaded" : "not loaded", second ? "the second image" : "not the second image");
	fflush(stdout);
	call_stack_ptr = 0; /* nothing below may unwind these */
	_exit(loaded && second ? 0 : 3);
}

/* A first image, then (in_way: after a folder of that name is made) another
 * one written by fn; written: whether it must be reported written (in place,
 * the log saying so, when want_in_place) or failed, the file left as it was. */
static int rwf_case(const char *what, const char *in_way, void (*fn)(void), bool written, bool want_in_place)
{
	ru_bad = 0;
	SP_CHECK(ru_image("rwf.dat"), "%s: the first %s image was not written", what, ru_fmt());
	size_t n0, n1;
	uint8_t *before = ru_bytes("rwf.dat", &n0);
	SP_CHECK(before && n0 > 64, "%s: the first image is %zu bytes", what, n0);
	if (in_way)
		SP_CHECK(!mkdir(in_way, 0700), "no folder %s", in_way);
	stack_push(ru_string(RWF_SECOND));	/* where the load finds it */
	int st = ru_elsewhere(fn);
	uint8_t *after = ru_bytes("rwf.dat", &n1);
	rwf_ok = strstr(ru_out, "RWF saved=1") != NULL;
	bool in_place = strstr(ru_out, "in place") != NULL;
	printf("RWF %s %s: save %s, file %zu bytes (before %zu), %s, temporary file %s\n", ru_fmt(), what,
	       rwf_ok ? "reported written" : "reported failed", n1, n0,
	       in_place ? "the log says in place" : "the log says nothing of in place",
	       ru_file_exists("rwf.dat.xs4tmp") ? "there" : "none");
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0, "%s: the save's process ended with status %d", what, st);
	RU_EXPECT(!ru_sanitizer(), "%s: a sanitizer report", what);
	RU_EXPECT(in_place == want_in_place, "%s: the log %s that it was written in place", what,
		  in_place ? "says" : "does not say");
	if (written) {
		RU_EXPECT(rwf_ok, "%s: the save was reported failed", what);
		RU_EXPECT(after && n1 > 64 && (n1 != n0 || memcmp(before, after, n0)) && !memcmp(before, after, 4),
			  "%s: the file does not have a new image", what);
		int rst = ru_elsewhere(rwf_read_back);
		RU_EXPECT(WIFEXITED(rst) && WEXITSTATUS(rst) == 0 && !ru_sanitizer(),
			  "%s: the file does not read back as the second image (status %d)", what, rst);
	} else {
		RU_EXPECT(!rwf_ok && strstr(ru_out, "RWF saved=0"), "%s: the save was not reported failed", what);
		RU_EXPECT(after && n1 == n0 && !memcmp(before, after, n0), "%s: the file is not the first image", what);
	}
	free(before);
	free(after);
	return ru_bad;
}

static int rwf1(void) { config.save_format = SAVE_FORMAT_RSM; int r = rwf_case("folder not writable", NULL, rwf_save_locked, true, true);
	RU_EXPECT(!ru_file_exists("rwf.dat.xs4tmp"), "a temporary file was left"); return r | ru_bad; }
static int rwf2(void) { config.save_format = SAVE_FORMAT_JSON; int r = rwf_case("folder not writable", NULL, rwf_save_locked, true, true);
	RU_EXPECT(!ru_file_exists("rwf.dat.xs4tmp"), "a temporary file was left"); return r | ru_bad; }
static int rwf3(void)
{
	config.save_format = SAVE_FORMAT_RSM;
	char path[PATH_MAX];
	ri_path(path, sizeof path, "rwf.dat.xs4tmp");
	int r = rwf_case("folder in the way", path, rwf_save, false, false);
	struct stat sb;
	RU_EXPECT(!stat(path, &sb) && S_ISDIR(sb.st_mode), "the folder in the way is gone");
	rmdir(path);
	return r | ru_bad;
}
static int rwf4(void) { config.save_format = SAVE_FORMAT_RSM; int r = rwf_case("folder writable", NULL, rwf_save, true, false);
	RU_EXPECT(!ru_file_exists("rwf.dat.xs4tmp"), "a temporary file was left"); return r | ru_bad; }

/* A real close-only error: the last byte is still buffered when the writer
 * returns. A separate, probe-only observed resume object records the writer's
 * result and the one fclose call; the normal probe uses the product object.
 * Each failure has a full-size-limit success control with the same image. */
static size_t rwf_close_size;
static bool rwf_close_in_place, rwf_close_fail;

static void rwf_close_calibrate(void)
{
	printf("RWF calibration saved=%d\n", ri_save("rwf-size.dat"));
}

static void rwf_close_save(void)
{
	struct rlimit old, lim;
	if (getrlimit(RLIMIT_FSIZE, &old))
		_exit(3);
	lim = old;
	lim.rlim_cur = rwf_close_size - (rwf_close_fail ? 1 : 0);
	signal(SIGXFSZ, SIG_IGN);
	if (setrlimit(RLIMIT_FSIZE, &lim))
		_exit(3);
	if (rwf_close_in_place)
		chmod(sp_dir, 0500);
	bool ok = ri_save("rwf.dat");
	if (rwf_close_in_place)
		chmod(sp_dir, 0700);
	if (setrlimit(RLIMIT_FSIZE, &old))
		_exit(3);
	printf("RWF close saved=%d full=%zu limit=%zu\n", ok, rwf_close_size,
	       rwf_close_size - (rwf_close_fail ? 1 : 0));
}

static int rwf_close_case(bool json, bool in_place, bool fail)
{
	config.save_format = json ? SAVE_FORMAT_JSON : SAVE_FORMAT_RSM;
	ru_bad = 0;
	SP_CHECK(ru_image("rwf.dat"), "the first %s image was not written", ru_fmt());
	size_t n0, n1, calibrated;
	uint8_t *before = ru_bytes("rwf.dat", &n0);
	SP_CHECK(before && n0 > 64, "the first image is %zu bytes", n0);
	stack_push(ru_string(RWF_SECOND));	/* where the load finds it */
	int st = ru_elsewhere(rwf_close_calibrate);
	uint8_t *sample = ru_bytes("rwf-size.dat", &calibrated);
	SP_CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer()
		 && strstr(ru_out, "RWF calibration saved=1") && sample && calibrated > 64,
		 "the full %s image was not calibrated", ru_fmt());
	free(sample);
	rwf_close_size = calibrated;
	rwf_close_in_place = in_place;
	rwf_close_fail = fail;
	st = ru_elsewhere(rwf_close_save);
	uint8_t *after = ru_bytes("rwf.dat", &n1);
	const char *warning = strstr(ru_out, "Failed to write save file ");
	const char *close_warning = warning ? strstr(warning, ": fclose: ") : NULL;
	char path[PATH_MAX];
	ri_path(path, sizeof path, in_place ? "rwf.dat" : "rwf.dat.xs4tmp");
	printf("RWF close %s %s %s: file=%zu full=%zu\n", ru_fmt(),
	       in_place ? "in place" : "temporary", fail ? "failure" : "control", n1, calibrated);
	RU_EXPECT(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !ru_sanitizer(),
		  "the close save's process ended with status %d", st);
	RU_EXPECT(strstr(ru_out, fail ? "RWF close saved=0" : "RWF close saved=1"),
		  "the close save result is wrong");
	RU_EXPECT((strstr(ru_out, "writing ") && strstr(ru_out, " in place")) == (in_place ? true : false),
		  "the in-place diagnostic is wrong");
	RU_EXPECT(!strstr(ru_out, "Failed to write save file:"), "the writer failed before fclose");
	if (fail) {
		RU_EXPECT(close_warning && strstr(warning, path) && strstr(close_warning, strerror(EFBIG)),
			  "missing fclose warning with save path and EFBIG reason");
		if (in_place)
			RU_EXPECT(after && n1 == calibrated - 1, "the in-place file was removed or has unexpected length");
		else
			RU_EXPECT(after && n1 == n0 && !memcmp(before, after, n0), "the previous image was not kept");
	} else {
		RU_EXPECT(!warning && !strstr(ru_out, "Failed to replace save file"), "a successful save warned of failure");
		RU_EXPECT(after && n1 == calibrated && (n1 != n0 || memcmp(before, after, n0)), "the control file was not updated");
		int rst = ru_elsewhere(rwf_read_back);
		RU_EXPECT(WIFEXITED(rst) && WEXITSTATUS(rst) == 0 && !ru_sanitizer(), "the control did not read back the second image");
	}
	RU_EXPECT(!ru_file_exists("rwf.dat.xs4tmp"), "a temporary file was left after close");
	free(before);
	free(after);
	return ru_bad;
}

static int rwf5(void) { return rwf_close_case(false, false, true); }
static int rwf6(void) { return rwf_close_case(false, false, false); }
static int rwf7(void) { return rwf_close_case(true, false, true); }
static int rwf8(void) { return rwf_close_case(true, false, false); }
static int rwf9(void) { return rwf_close_case(false, true, true); }
static int rwf10(void) { return rwf_close_case(false, true, false); }
static int rwf11(void) { return rwf_close_case(true, true, true); }
static int rwf12(void) { return rwf_close_case(true, true, false); }

static int test_resume_write_fallback(void)
{
	sp_setup_dir();
	sp_run("RWF1 rsm folder not writable, file writable", rwf1);
	sp_run("RWF2 json folder not writable, file writable", rwf2);
	sp_run("RWF3 rsm folder with the temporary file's name", rwf3);
	sp_run("RWF4 rsm folder writable", rwf4);
	sp_run("RWF5 rsm temporary close failure", rwf5);
	sp_run("RWF6 rsm temporary close control", rwf6);
	sp_run("RWF7 json temporary close failure", rwf7);
	sp_run("RWF8 json temporary close control", rwf8);
	sp_run("RWF9 rsm in-place close failure", rwf9);
	sp_run("RWF10 rsm in-place close control", rwf10);
	sp_run("RWF11 json in-place close failure", rwf11);
	sp_run("RWF12 json in-place close control", rwf12);
	sp_remove_dir();
	printf("RESUME-WRITE-FALLBACK summary: %d/%d case(s) failed\n", sp_failed_cases, sp_cases);
	return sp_failed_cases ? 89 : 0;
}
