/* live-input: steps added to the scheduled input while the program runs
 * (XSYS4_AUTO_INPUT_FILE), the shot step and the state file
 * (XSYS4_STATE_FILE), test facilities of src/input.c.
 *
 *   LI1  lines are read with the schedule's own step parser: absolute times,
 *        a leading '@' that makes every time of its line relative to when
 *        the line was read, ';' between steps, comments, CRLF, empty lines,
 *        steps not understood (counted, skipped).
 *   LI2  lines appended while the steps run are read once each and run in
 *        order: three rounds of 1000 key steps, each round appended when the
 *        one before is over; the step numbers in the log go on across the
 *        rounds although the steps that are over are dropped.
 *   LI3  only complete lines: a line written in three pieces is read when
 *        its line break is there; a line of exactly 4096 characters that
 *        crosses the reader's buffer is read.
 *   LI4  a file that is not there (one warning, then read once it is
 *        there), cut short (read again from its start), replaced by a rename
 *        (the new file from its start), removed, a directory and a FIFO at
 *        the path (warned once, nothing blocks).
 *   LI5  a line longer than 4096 characters, also when it comes in pieces
 *        over several reads, is skipped and counted once; the lines after it
 *        are read.
 *   LI6  at most 4096 steps wait: 6000 lines written at once are taken as
 *        the steps run, all of them in order, none lost; the first read
 *        stops with exactly 4096 waiting.
 *   LI7  one acknowledgement line in the log for each read that took lines,
 *        with its counts; none for a read that found nothing new.
 *   LI8  shot,NAME: names of 1 to 64 letters, digits, '-' and '_' only, not
 *        one of the periodic shots' names, not a file that is already there
 *        or a name already asked for, at most 16 waiting, only with
 *        XSYS4_SCREENSHOT_DIR; the next shot asked for is handed out in
 *        order, and the write puts the whole PNG under its name at once
 *        (written to "<name>.part" and renamed: with a directory at
 *        "<name>.part" nothing is written under the name).
 *   LI9  the state file: written at once and then every 500 ms, each time to
 *        "<path>.tmp" and renamed (a new file each time; a write that fails
 *        leaves the last one whole, and warns once); valid JSON with the
 *        time, the bottom eight and top four call frames by number and name
 *        in UTF-8, the last message by number and text (escaped, in the
 *        game's encoding: SJIS or GBK), the steps added, started and
 *        waiting, what the input file reader saw, the message boxes asked
 *        (open while a box is shown, then its answer) and the last shot.
 *   LI10 nothing of it without the two variables: no read, no state file,
 *        no log line, and the entry points do nothing.
 *   LI11 the production path: handle_events on SDL's clock reads lines
 *        appended while it runs and writes the state file; no step warps
 *        the desktop cursor.
 *   LI12 the shots through gfx_swap (a windowless GL context): one asked
 *        for is taken at the next frame, one a frame, after the periodic
 *        one, as a PNG of the main surface's size under its name; with a
 *        directory at "<name>.part" it is not written under its name and the
 *        log says so; the state file counts both kinds.
 *   LI13 the desktop cursor: mouse_set_pos (what the HLLs call) warps it with
 *        the switches off (LI13, a control) and does not with only
 *        XSYS4_AUTO_INPUT_FILE set (LI13b), XSYS4_NO_DESKTOP_WARP unset.
 *   LI14 times: a line with a negative time (first form, with '@', other
 *        forms) or with a time that '@' puts past the clock's range is
 *        refused whole and the lines after it run; a large time in the
 *        range is waited for, and the state file's steps.next_t gives it
 *        (null when no step waits).
 *   LI15 with XSYS4_AUTO_CLICK_SEQ the file's steps run after its steps
 *        (LI15); XSYS4_AUTO_CLICK does not click while the file is set
 *        (LI15b); the state file alone (LI15c).
 *   LI16 an MSG instruction run by the VM (execute_instruction) gives the
 *        state file its message number and count.
 *   LI17 a file that is there but cannot be opened (warned once, the state
 *        file says so, read once it can be); shot names refused: XSYS4_ in
 *        capitals, "shot" alone, a "<name>.part" that is there (LI17); a
 *        path too long for PATH_MAX (LI17b); one look reads at most 64 KiB
 *        (LI17c).
 *   LI18 the state file's frames: every frame's function name from the
 *        bottom up, also those between bottom and top, at most 64.
 *
 * The functions this change added are taken with dlsym; without them a case
 * prints NO SYMBOL and fails. Each case runs in a fork of its own, in a
 * directory of its own under XS4_SAVE_TMP. No game assets; GL (windowless)
 * only in LI12.
 */
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

static int lv_failures;
#define LV_CHECK(c, ...) do { if (!(c)) { printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); lv_failures++; } } while (0)

static char lv_dir[PATH_MAX];

static void lv_mkdir(void)
{
	const char *base = getenv("XS4_SAVE_TMP");
	snprintf(lv_dir, sizeof(lv_dir), "%s/xs4-live-XXXXXX", base && *base ? base : "/tmp");
	if (!mkdtemp(lv_dir)) {
		printf("  FAIL: mkdtemp %s: %s\n", lv_dir, strerror(errno));
		lv_failures++;
	}
}

static const char *lv_path(const char *name)
{
	static char ring[8][PATH_MAX];
	static int k;
	char *o = ring[k++ & 7];
	snprintf(o, PATH_MAX, "%s/%s", lv_dir, name);
	return o;
}

static void lv_put(const char *name, const char *mode, const char *fmt, ...)
{
	va_list ap;
	FILE *f = fopen(lv_path(name), mode);
	if (!f) {
		printf("  FAIL: open %s: %s\n", name, strerror(errno));
		lv_failures++;
		return;
	}
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fclose(f);
}

static char *lv_slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	size_t cap = 4096, n = 0;
	char *buf = malloc(cap);
	for (size_t r; (r = fread(buf + n, 1, cap - n - 1, f)) > 0; ) {
		n += r;
		if (cap - n < 2)
			buf = realloc(buf, cap *= 2);
	}
	fclose(f);
	buf[n] = '\0';
	if (len)
		*len = n;
	return buf;
}

static void lv_rm_tree(const char *path)
{
	struct stat st;
	if (lstat(path, &st))
		return;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			char sub[PATH_MAX];
			snprintf(sub, sizeof(sub), "%s/%s", path, e->d_name);
			lv_rm_tree(sub);
		}
		if (d)
			closedir(d);
		rmdir(path);
	} else {
		unlink(path);
	}
}

/* stderr (the WARNINGs) into a file of the case's directory. */
static char lv_log_path[PATH_MAX];
static void lv_log_start(void)
{
	snprintf(lv_log_path, sizeof(lv_log_path), "%s/stderr.txt", lv_dir);
	fflush(stderr);
	int fd = open(lv_log_path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
	if (fd >= 0) {
		dup2(fd, 2);
		close(fd);
	}
}

static char *lv_log(void)
{
	fflush(stderr);
	char *s = lv_slurp(lv_log_path, NULL);
	return s ? s : strdup("");
}

static int lv_count(const char *hay, const char *needle)
{
	int n = 0;
	for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle))
		n++;
	return n;
}

/* The environment of a case, read by the first handle_events. */
static uint32_t lv_base;
/* Set by a case before lv_start: XSYS4_AUTO_CLICK_SEQ and XSYS4_AUTO_CLICK
 * (NULL: unset), and XSYS4_SCREENSHOT_DIR as given (NULL: from `shots`). */
static const char *lv_seq, *lv_auto_click, *lv_shot_dir;
static bool lv_start(const char *input, const char *state, const char *shots)
{
	if (lv_seq)
		setenv("XSYS4_AUTO_CLICK_SEQ", lv_seq, 1);
	else
		unsetenv("XSYS4_AUTO_CLICK_SEQ");
	if (lv_auto_click)
		setenv("XSYS4_AUTO_CLICK", lv_auto_click, 1);
	else
		unsetenv("XSYS4_AUTO_CLICK");
	unsetenv("XSYS4_AUTO_MSGBOX");
	/* NULL: not set; "": set to nothing; else a name in the case's directory */
	const char *vars[3] = { "XSYS4_AUTO_INPUT_FILE", "XSYS4_STATE_FILE", "XSYS4_SCREENSHOT_DIR" };
	const char *names[3] = { input, state, shots };
	for (int i = 0; i < 3; i++) {
		if (!names[i])
			unsetenv(vars[i]);
		else
			setenv(vars[i], *names[i] ? lv_path(names[i]) : "", 1);
	}
	if (lv_shot_dir)
		setenv("XSYS4_SCREENSHOT_DIR", lv_shot_dir, 1);
	if (SDL_Init(SDL_INIT_EVENTS)) {
		printf("  FAIL: SDL_Init: %s\n", SDL_GetError());
		lv_failures++;
		return false;
	}
	sdl.w = 1280;
	sdl.h = 720;
	sdl.viewport = (SDL_Rect){ 0, 0, 1280, 720 };
	memset(key_state, 0, VK_NR_KEYCODES * sizeof(bool));
	au_warps = 0;
	/* handle_events pumps at most once per millisecond of SDL's clock and
	 * skips a call in the millisecond of the one before, which a fresh
	 * process's first call can be in (its clock and the last pump both 0):
	 * twice, 2 ms apart, so that one of them reads the variables. */
	SDL_Delay(2);
	handle_events();
	SDL_Delay(2);
	handle_events();
	/* Far ahead of SDL's clock: the times the cases pass are their own. */
	lv_base = SDL_GetTicks() + 1000000;
	return true;
}

static void lv_at(uint32_t t)
{
	input_auto_update(lv_base + t);
}

/* Updates from t0 to t1 one ms apart; the presses of vk (rising edges). */
static int lv_run_keys(uint32_t t0, uint32_t t1, int vk)
{
	int presses = 0;
	bool was = key_state[vk];
	for (uint32_t t = t0; t <= t1; t++) {
		lv_at(t);
		if (key_state[vk] && !was)
			presses++;
		was = key_state[vk];
	}
	return presses;
}

/* The same for two keys at once: steps run one after the other, so the
 * second key of two lines read together is pressed in the same span. */
static void lv_run_keys2(uint32_t t0, uint32_t t1, int vk_a, int *pa, int vk_b, int *pb)
{
	bool was_a = key_state[vk_a], was_b = key_state[vk_b];
	*pa = *pb = 0;
	for (uint32_t t = t0; t <= t1; t++) {
		lv_at(t);
		if (key_state[vk_a] && !was_a)
			(*pa)++;
		if (key_state[vk_b] && !was_b)
			(*pb)++;
		was_a = key_state[vk_a];
		was_b = key_state[vk_b];
	}
}

static void *lv_sym(const char *name)
{
	void *p = dlsym(RTLD_DEFAULT, name);
	if (!p) {
		printf("  NO SYMBOL %s\n", name);
		lv_failures++;
	}
	return p;
}

/* --- a small JSON reader for the state file ----------------------------- */

static const char *lv_jv(const char *p);
static const char *lv_jws(const char *p) { while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++; return p; }
static const char *lv_jstr(const char *p)
{
	if (*p != '"')
		return NULL;
	for (p++; *p != '"'; p++) {
		if ((unsigned char)*p < 0x20)
			return NULL;
		if (*p == '\\') {
			p++;
			if (*p == 'u') {
				for (int i = 1; i <= 4; i++)
					if (!isxdigit((unsigned char)p[i]))
						return NULL;
				p += 4;
			} else if (!strchr("\"\\/bfnrt", *p) || !*p) {
				return NULL;
			}
		}
	}
	return p + 1;
}
static const char *lv_jv(const char *p)
{
	p = lv_jws(p);
	if (*p == '{' || *p == '[') {
		char close = *p == '{' ? '}' : ']';
		p = lv_jws(p + 1);
		if (*p == close)
			return p + 1;
		for (;;) {
			if (close == '}') {
				if (!(p = lv_jstr(lv_jws(p))))
					return NULL;
				p = lv_jws(p);
				if (*p++ != ':')
					return NULL;
			}
			if (!(p = lv_jv(p)))
				return NULL;
			p = lv_jws(p);
			if (*p == close)
				return p + 1;
			if (*p++ != ',')
				return NULL;
		}
	}
	if (*p == '"')
		return lv_jstr(p);
	if (!strncmp(p, "true", 4) || !strncmp(p, "null", 4))
		return p + 4;
	if (!strncmp(p, "false", 5))
		return p + 5;
	char *end;
	strtod(p, &end);
	return end == p ? NULL : end;
}
static bool lv_json_valid(const char *s)
{
	const char *e = lv_jv(s);
	return e && !*lv_jws(e);
}

/* The text of the value of "key" in the object `obj` (its first level). */
static bool lv_jget(const char *obj, const char *key, char *out, size_t size)
{
	const char *p = lv_jws(obj);
	if (*p != '{')
		return false;
	p = lv_jws(p + 1);
	while (*p == '"') {
		const char *k = p + 1, *ke = lv_jstr(p);
		if (!ke)
			return false;
		const char *v = lv_jws(lv_jws(ke) + 1);
		const char *ve = lv_jv(v);
		if (!ve)
			return false;
		if ((size_t)(ke - 1 - k) == strlen(key) && !strncmp(k, key, ke - 1 - k)) {
			size_t n = ve - v;
			if (n >= size)
				n = size - 1;
			memcpy(out, v, n);
			out[n] = '\0';
			return true;
		}
		p = lv_jws(ve);
		if (*p == ',')
			p = lv_jws(p + 1);
	}
	return false;
}

/* "a.b.c": nested objects; returns the value's text (static ring). */
static const char *lv_jpath(const char *json, const char *path)
{
	static char ring[4][16384];
	static int k;
	char *cur = ring[k++ & 3];
	snprintf(cur, sizeof(ring[0]), "%s", json ? json : "");
	char key[64];
	for (const char *p = path; *p; ) {
		const char *dot = strchr(p, '.');
		size_t n = dot ? (size_t)(dot - p) : strlen(p);
		snprintf(key, sizeof(key), "%.*s", (int)n, p);
		char tmp[16384];
		if (!lv_jget(cur, key, tmp, sizeof(tmp)))
			return NULL;
		strcpy(cur, tmp);
		p += n + (dot ? 1 : 0);
	}
	return cur;
}

static long lv_jint(const char *json, const char *path)
{
	const char *v = lv_jpath(json, path);
	return v ? strtol(v, NULL, 10) : -999999;
}

/* What the state writer is to put between quotes for a UTF-8 text. */
static void lv_escape(const char *s, char *out, size_t size)
{
	size_t n = 0;
	for (; *s && n + 8 < size; s++) {
		unsigned char c = *s;
		if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = c; }
		else if (c == '\n') { out[n++] = '\\'; out[n++] = 'n'; }
		else if (c == '\t') { out[n++] = '\\'; out[n++] = 't'; }
		else if (c == '\r') { out[n++] = '\\'; out[n++] = 'r'; }
		else if (c < 0x20) n += snprintf(out + n, size - n, "\\u%04x", c);
		else out[n++] = c;
	}
	out[n] = '\0';
}

static char *lv_state(void)
{
	return lv_slurp(lv_path("state.json"), NULL);
}

static long lv_ino(const char *name)
{
	struct stat st;
	return stat(lv_path(name), &st) ? -1 : (long)st.st_ino;
}

static bool lv_exists(const char *name)
{
	struct stat st;
	return !lstat(lv_path(name), &st);
}

/* --- the cases ---------------------------------------------------------- */

/* LI1 */
static void lv_parse(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	/* read at 100: relative to 100 */
	lv_put("in.txt", "w", "# a comment line\r\n\r\n@key,200,66,100\n");
	lv_at(100);
	lv_at(299);
	LV_CHECK(!key_state[66], "an '@' step at 200 after the read at 100 was pressed at 299");
	lv_at(300);
	LV_CHECK(key_state[66], "an '@' step at 200 after the read at 100 was not pressed at 300");
	lv_at(400);
	LV_CHECK(!key_state[66], "the '@' key step was not released after 100 ms");
	/* absolute time, a comment after the step and CRLF */
	lv_put("in.txt", "a", "key,%u,65,100 # pressed at its own time\r\n", lv_base + 1000);
	lv_at(500);
	lv_at(999);
	LV_CHECK(!key_state[65], "an absolute step at 1000 (read at 500) was pressed at 999");
	lv_at(1000);
	LV_CHECK(key_state[65], "an absolute step at 1000 was not pressed at 1000");
	lv_at(1100);
	/* the first form with '@', and two steps on one '@' line */
	lv_put("in.txt", "a", "@300,30,40\n");
	lv_at(1500);
	lv_at(1799);
	int x, y;
	mouse_peek_pos(&x, &y);
	LV_CHECK(!key_state[VK_LBUTTON], "the '@' first-form click at 300 after 1500 was pressed at 1799");
	lv_at(1800);
	mouse_peek_pos(&x, &y);
	LV_CHECK(key_state[VK_LBUTTON] && x == 30 && y == 40, "the '@' first-form click was not pressed at (30,40) at 1800: L%d (%d,%d)",
		 key_state[VK_LBUTTON], x, y);
	lv_at(1900);
	lv_at(1901);
	lv_put("in.txt", "a", "@move,0,10,20;key,50,67,0\nnonsense\nclick,1,2\n  \t\n");
	lv_at(2000);
	mouse_peek_pos(&x, &y);
	LV_CHECK(x == 10 && y == 20, "the '@' move at 0 after the read at 2000 is not there at 2000: (%d,%d)", x, y);
	lv_at(2001);
	lv_at(2049);
	LV_CHECK(!key_state[67], "the second '@' step of a line (50) was pressed at 2049");
	lv_at(2050);
	LV_CHECK(key_state[67], "the second '@' step of a line (50) was not pressed at 2050");
	lv_at(2600);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "not understood, skipped") == 2, "%d step(s) reported not understood, want 2 (nonsense, click,1,2)",
		 lv_count(log, "not understood, skipped"));
	char *st = lv_state();
	LV_CHECK(st && lv_json_valid(st), "the state file is not valid JSON: %s", st ? st : "(none)");
	LV_CHECK(lv_jint(st, "input_file.lines") == 9, "input_file.lines %ld, want 9", lv_jint(st, "input_file.lines"));
	LV_CHECK(lv_jint(st, "input_file.not_understood") == 2, "input_file.not_understood %ld, want 2",
		 lv_jint(st, "input_file.not_understood"));
	LV_CHECK(lv_jint(st, "steps.added") == 5 && lv_jint(st, "steps.started") == 5 && lv_jint(st, "steps.waiting") == 0,
		 "steps added %ld started %ld waiting %ld, want 5 5 0", lv_jint(st, "steps.added"), lv_jint(st, "steps.started"),
		 lv_jint(st, "steps.waiting"));
	free(st);
	free(log);
	printf("  LI1 parse, '@' times, comments, CRLF, steps not understood\n");
}

/* LI2 */
static void lv_append(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	uint32_t t = 100;
	int presses = 0;
	for (int round = 0; round < 3; round++) {
		FILE *f = fopen(lv_path("in.txt"), "a");
		for (int i = 0; i < 1000; i++)
			fprintf(f, "key,0,70,0\n");
		fclose(f);
		/* two updates a step at most, the reads every 50 ms */
		presses += lv_run_keys(t, t + 2600, 70);
		t += 2700;
	}
	LV_CHECK(presses == 3000, "%d presses of the 3000 key steps", presses);
	char *log = lv_log();
	LV_CHECK(strstr(log, "Auto-input #2999 key 70 0ms") != NULL, "the log does not number the last step #2999");
	LV_CHECK(!strstr(log, "Auto-input #3000 "), "the log has a step #3000");
	LV_CHECK(lv_count(log, " key 70 0ms at ") == 3000, "%d steps started in the log, want 3000", lv_count(log, " key 70 0ms at "));
	lv_at(t + 600);
	char *st = lv_state();
	LV_CHECK(lv_jint(st, "steps.added") == 3000 && lv_jint(st, "steps.started") == 3000 && lv_jint(st, "steps.waiting") == 0,
		 "steps added %ld started %ld waiting %ld, want 3000 3000 0", lv_jint(st, "steps.added"), lv_jint(st, "steps.started"),
		 lv_jint(st, "steps.waiting"));
	LV_CHECK(lv_jint(st, "input_file.lines") == 3000 && lv_jint(st, "input_file.bytes") == 3000 * 11,
		 "input_file lines %ld bytes %ld, want 3000 and 33000", lv_jint(st, "input_file.lines"), lv_jint(st, "input_file.bytes"));
	free(st);
	free(log);
	printf("  LI2 appended while running: 3000 steps, each once, in order\n");
}

/* LI3 */
static void lv_complete(void)
{
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	lv_at(0);
	lv_put("in.txt", "w", "key,0,71");
	int p = lv_run_keys(100, 300, 71);
	lv_put("in.txt", "a", ",50");
	p += lv_run_keys(301, 500, 71);
	LV_CHECK(p == 0, "a line without its line break was read (%d presses)", p);
	char *log = lv_log();
	LV_CHECK(!strstr(log, "Auto-input file: read"), "a read with no complete line was acknowledged");
	free(log);
	lv_put("in.txt", "a", "\n");
	p = lv_run_keys(501, 700, 71);
	LV_CHECK(p == 1, "the line was not read once its line break came (%d presses)", p);
	/* exactly 4096 characters: a step padded with blanks and a comment */
	char line[4200];
	int n = snprintf(line, sizeof(line), "key,0,72,10 #");
	memset(line + n, 'p', 4096 - n);
	line[4096] = '\0';
	lv_put("in.txt", "a", "%s\n", line);
	p = lv_run_keys(701, 900, 72);
	LV_CHECK(p == 1, "a line of 4096 characters was not read (%d presses)", p);
	log = lv_log();
	LV_CHECK(!strstr(log, "too long"), "a line of 4096 characters was called too long");
	free(log);
	printf("  LI3 complete lines only\n");
}

/* LI4 */
static void lv_files(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	for (uint32_t t = 0; t < 1000; t += 10)
		lv_at(t);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "Auto-input file: cannot read") == 1, "%d warning(s) for the file that is not there, want 1",
		 lv_count(log, "Auto-input file: cannot read"));
	free(log);
	char *st = lv_state();
	const char *s = lv_jpath(st, "input_file.status");
	LV_CHECK(s && !strcmp(s, "\"missing\""), "input_file.status %s, want \"missing\"", s ? s : "(none)");
	free(st);
	/* there now */
	lv_put("in.txt", "w", "key,0,73,20\n");
	int p = lv_run_keys(1000, 1200, 73);
	LV_CHECK(p == 1, "the file that came was not read (%d presses)", p);
	/* cut short and written again from its start */
	lv_put("in.txt", "w", "key,0,74,9\n");
	p = lv_run_keys(1201, 1400, 74);
	LV_CHECK(p == 1, "the file cut short was not read again from its start (%d presses)", p);
	log = lv_log();
	LV_CHECK(lv_count(log, "is shorter than what was read") == 1, "no warning for the file cut short");
	free(log);
	/* replaced by a rename */
	lv_put("new.txt", "w", "key,0,75,9\nkey,0,76,9\n");
	rename(lv_path("new.txt"), lv_path("in.txt"));
	/* read from the start: both lines (from the byte read before: only the second) */
	int p75, p76;
	lv_run_keys2(1401, 1800, 75, &p75, 76, &p76);
	LV_CHECK(p75 == 1 && p76 == 1, "the file put in place by a rename was not read from its start (%d and %d presses)", p75, p76);
	/* removed, then there again */
	unlink(lv_path("in.txt"));
	for (uint32_t t = 1801; t < 2200; t += 10)
		lv_at(t);
	lv_put("in.txt", "w", "key,0,77,9\n");
	p = lv_run_keys(2200, 2400, 77);
	LV_CHECK(p == 1, "the file made again was not read from its start (%d presses)", p);
	/* a directory and a FIFO in its place */
	unlink(lv_path("in.txt"));
	mkdir(lv_path("in.txt"), 0755);
	for (uint32_t t = 2401; t < 2800; t += 10)
		lv_at(t);
	rmdir(lv_path("in.txt"));
	/* not there for longer than a look's interval, so that the reader sees it gone */
	for (uint32_t t = 2800; t < 2850; t += 10)
		lv_at(t);
	LV_CHECK(!mkfifo(lv_path("in.txt"), 0644), "mkfifo: %s", strerror(errno));
	alarm(20);
	for (uint32_t t = 2851; t < 3200; t += 10)
		lv_at(t);
	unlink(lv_path("in.txt"));
	log = lv_log();
	LV_CHECK(lv_count(log, "is not a regular file") == 2, "%d warning(s) for the directory and the FIFO, want 2",
		 lv_count(log, "is not a regular file"));
	LV_CHECK(lv_count(log, "Auto-input file: cannot read") == 3, "%d warning(s) for the file not there, want 3 (start, removed, between)",
		 lv_count(log, "Auto-input file: cannot read"));
	free(log);
	printf("  LI4 not there, cut short, replaced, removed, a directory, a FIFO\n");
}

/* LI5 */
static void lv_long(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	char big[6001];
	memset(big, 'x', 6000);
	big[6000] = '\0';
	lv_put("in.txt", "w", "%.5000s\nkey,0,78,10\n", big);
	int p = lv_run_keys(100, 300, 78);
	LV_CHECK(p == 1, "the line after a line of 5000 characters was not read (%d presses)", p);
	/* in pieces over several reads */
	lv_put("in.txt", "a", "%.3000s", big);
	lv_run_keys(301, 400, 79);
	lv_put("in.txt", "a", "%.3000s", big);
	lv_run_keys(401, 500, 79);
	lv_put("in.txt", "a", "%.1000s\nkey,0,79,10\n", big);
	p = lv_run_keys(501, 700, 79);
	LV_CHECK(p == 1, "the line after a long line in pieces was not read (%d presses)", p);
	/* 4097 */
	lv_put("in.txt", "a", "key,0,80,10 #%.4084s\nkey,0,81,10\n", big);
	int p80, p81;
	lv_run_keys2(701, 1100, 80, &p80, 81, &p81);
	LV_CHECK(p80 == 0, "a step on a line of 4097 characters was run");
	LV_CHECK(p81 == 1, "the line after the line of 4097 characters was not read (%d presses)", p81);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "too long") == 3, "%d warning(s) of a line too long, want 3", lv_count(log, "too long"));
	free(log);
	lv_at(1700);
	char *st = lv_state();
	LV_CHECK(lv_jint(st, "input_file.too_long") == 3, "input_file.too_long %ld, want 3", lv_jint(st, "input_file.too_long"));
	LV_CHECK(lv_jint(st, "input_file.lines") == 6, "input_file.lines %ld, want 6 (3 long, 3 steps)", lv_jint(st, "input_file.lines"));
	free(st);
	printf("  LI5 lines too long\n");
}

/* LI6 */
static void lv_limit(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	FILE *f = fopen(lv_path("in.txt"), "w");
	for (int i = 0; i < 6000; i++)
		fprintf(f, "key,0,82,0\n");
	fclose(f);
	/* the first read at 100, a state write at 500 */
	int p = lv_run_keys(100, 520, 82);
	char *st = lv_state();
	long waiting = lv_jint(st, "steps.waiting"), added = lv_jint(st, "steps.added"), started = lv_jint(st, "steps.started");
	LV_CHECK(waiting > 0 && waiting <= 4096 && added - started == waiting && added < 6000,
		 "at 500: %ld added, %ld started, %ld waiting (want at most 4096 waiting)", added, started, waiting);
	free(st);
	p += lv_run_keys(521, 521 + 13000, 82);
	LV_CHECK(p == 6000, "%d of the 6000 steps ran", p);
	char *log = lv_log();
	int max_waiting = 0, reads = 0;
	for (const char *q = log; (q = strstr(q, "step(s) waiting")); q++) {
		const char *b = q;
		while (b > log && b[-1] != ' ')
			b--;
		const char *c = b - 1;
		while (c > log && c[-1] != ' ')
			c--;
		int w = atoi(c);
		reads++;
		if (w > max_waiting)
			max_waiting = w;
	}
	LV_CHECK(reads >= 2 && max_waiting <= 4096, "%d read(s), at most %d step(s) waiting after a read", reads, max_waiting);
	/* the first read: lines up to the maximum, none started yet */
	const char *first = strstr(log, "Auto-input file: read ");
	const char *eol = first ? strchr(first, '\n') : NULL;
	char ack[512] = "";
	if (first)
		snprintf(ack, sizeof(ack), "%.*s", (int)(eol ? eol - first : (long)strlen(first)), first);
	LV_CHECK(strstr(ack, "read 4096 line(s)") && strstr(ack, "; 4096 step(s) waiting"),
		 "the first read is not 4096 lines with 4096 steps waiting: %s", ack);
	free(log);
	printf("  LI6 at most 4096 steps wait (%d reads, at most %d waiting)\n", reads, max_waiting);
}

/* LI7 */
static void lv_ack(void)
{
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	lv_at(0);
	lv_put("in.txt", "w", "key,0,83,10\nbad\n@key,0,84,10\n");
	lv_at(100);
	for (uint32_t t = 101; t < 600; t++)
		lv_at(t);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "Auto-input file: read 3 line(s)") == 1, "no acknowledgement of the 3 lines");
	LV_CHECK(lv_count(log, "Auto-input file: read") == 1, "%d acknowledgement(s), want 1 (none for reads that find nothing)",
		 lv_count(log, "Auto-input file: read"));
	LV_CHECK(strstr(log, "2 step(s) added, 1 not understood") != NULL, "the acknowledgement does not count 2 steps and 1 not understood");
	LV_CHECK(strstr(log, "to byte 29:") != NULL, "the acknowledgement does not give the byte read up to (29)");
	free(log);
	lv_put("in.txt", "a", "key,0,85,10\n");
	lv_at(700);
	log = lv_log();
	LV_CHECK(lv_count(log, "Auto-input file: read 1 line(s)") == 1, "no acknowledgement of the appended line");
	free(log);
	printf("  LI7 acknowledgements\n");
}

/* LI8 */
static void lv_shots(void)
{
	const char *(*next)(void) = (const char *(*)(void))lv_sym("input_auto_shot_next");
	void (*write_atomic)(void *, int, int, const char *, enum cg_type) =
		(void (*)(void *, int, int, const char *, enum cg_type))lv_sym("gfx_write_pixels_async_atomic");
	mkdir(lv_path("shots"), 0755);
	lv_put("shots/there.png", "w", "x");
	lv_log_start();
	if (!lv_start("in.txt", "state.json", "shots"))
		return;
	lv_at(0);
	char n64[65], n65[66];
	memset(n64, 'a', 64);
	n64[64] = '\0';
	memset(n65, 'b', 65);
	n65[65] = '\0';
	lv_put("in.txt", "w", "shot,good_1\nshot,a/b\nshot,../x\nshot,\nshot,a.png\nshot,with space\nshot,%s\nshot,xsys4_t00\n"
	       "shot,ok-2,extra\nshot,good_1\nshot,there\nshot,%s\nshot, Trim-3 \n", n65, n64);
	lv_at(100);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "Auto-input file: shot ") == 13, "%d shot line(s) in the log, want 13", lv_count(log, "Auto-input file: shot "));
	LV_CHECK(lv_count(log, "refused") == 10, "%d shot(s) refused, want 10", lv_count(log, "refused"));
	LV_CHECK(strstr(log, "3 shot(s)") != NULL, "the acknowledgement does not count 3 shots");
	free(log);
	/* the symbols only after the checks of the log, which do not need them */
	if (!next || !write_atomic)
		return;
	char w64[80];
	snprintf(w64, sizeof(w64), "%s.png", n64);
	const char *want[] = { "good_1.png", w64, "Trim-3.png" };
	for (int i = 0; i < 3; i++) {
		const char *p = next();
		char exp[PATH_MAX];
		snprintf(exp, sizeof(exp), "%s/%s", lv_path("shots"), want[i]);
		LV_CHECK(p && !strcmp(p, exp), "shot %d: %s, want %s", i, p ? p : "(none)", exp);
		if (!p)
			continue;
		int w = 8, h = 4;
		void *pixels = calloc(w * h, 4);
		write_atomic(pixels, w, h, p, ALCG_PNG);
		gfx_wait_pixels_writes();
		char rel[128], part[160];
		snprintf(rel, sizeof(rel), "shots/%s", want[i]);
		snprintf(part, sizeof(part), "shots/%s.part", want[i]);
		size_t len = 0;
		char *png = lv_slurp(lv_path(rel), &len);
		LV_CHECK(png && len > 8 && !memcmp(png, "\x89PNG\r\n\x1a\n", 8), "%s is not a PNG after the write", want[i]);
		free(png);
		LV_CHECK(!lv_exists(part), "%s is left", part);
	}
	LV_CHECK(next() == NULL, "a fourth shot was handed out");
	lv_at(700);
	char *st = lv_state();
	const char *last = lv_jpath(st, "shot.last");
	LV_CHECK(last && !strcmp(last, "\"Trim-3.png\""), "shot.last %s, want \"Trim-3.png\"", last ? last : "(none)");
	LV_CHECK(lv_jint(st, "shot.count") == 3 && lv_jint(st, "shot.waiting") == 0, "shot count %ld waiting %ld, want 3 and 0",
		 lv_jint(st, "shot.count"), lv_jint(st, "shot.waiting"));
	free(st);
	/* at most 16 waiting */
	FILE *f = fopen(lv_path("in.txt"), "a");
	for (int i = 0; i < 17; i++)
		fprintf(f, "shot,many_%d\n", i);
	fclose(f);
	lv_at(800);
	log = lv_log();
	LV_CHECK(lv_count(log, "refused") == 11 && strstr(log, "many_16 refused"), "the 17th shot waiting was not refused");
	free(log);
	int handed = 0;
	while (next())
		handed++;
	LV_CHECK(handed == 16, "%d shots handed out, want 16", handed);
	/* the existing file is untouched */
	char *there = lv_slurp(lv_path("shots/there.png"), NULL);
	LV_CHECK(there && !strcmp(there, "x"), "the file that was there was written over");
	free(there);
	/* a directory at "<name>.part": the write fails, nothing under the name */
	mkdir(lv_path("shots/partdir.png.part"), 0755);
	void *pixels = calloc(8 * 4, 4);
	write_atomic(pixels, 8, 4, lv_path("shots/partdir.png"), ALCG_PNG);
	gfx_wait_pixels_writes();
	LV_CHECK(!lv_exists("shots/partdir.png"), "with a directory at partdir.png.part, partdir.png was written");
	log = lv_log();
	LV_CHECK(strstr(log, "Shot not written") && strstr(log, "partdir.png"), "the shot that could not be written is not in the log");
	free(log);
	printf("  LI8 shot names, order, the whole file at once\n");
}

static void lv_shots_no_dir(void)
{
	const char *(*next)(void) = (const char *(*)(void))lv_sym("input_auto_shot_next");
	lv_log_start();
	if (!next || !lv_start("in.txt", NULL, NULL))
		return;
	lv_at(0);
	lv_put("in.txt", "w", "shot,fine\n");
	lv_at(100);
	char *log = lv_log();
	LV_CHECK(strstr(log, "shot fine refused") && strstr(log, "XSYS4_SCREENSHOT_DIR"), "a shot without XSYS4_SCREENSHOT_DIR was not refused");
	free(log);
	LV_CHECK(next() == NULL, "a shot without XSYS4_SCREENSHOT_DIR was handed out");
	printf("  LI8 no shot without XSYS4_SCREENSHOT_DIR\n");
}

/* LI9 */
static char lv_box_state[16384];
static int lv_box_show(const SDL_MessageBoxData *box, int *button)
{
	(void)box;
	char *st = lv_state();
	snprintf(lv_box_state, sizeof(lv_box_state), "%s", st ? st : "");
	free(st);
	*button = 0;
	return 0;
}

static void lv_state_case(void)
{
	/* without the symbol the checks run all the same (and fail on what the
	 * state file says, or that there is none) */
	void (*message)(int) = (void (*)(int))lv_sym("input_state_message");
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	char *st0 = lv_state();
	long w0 = lv_jint(st0, "writes");
	free(st0);
	long ino0 = lv_ino("state.json");
	lv_at(100);
	char *st = lv_state();
	LV_CHECK(lv_jint(st, "writes") == w0, "written again 100 ms after a write");
	free(st);
	lv_at(500);
	st = lv_state();
	LV_CHECK(lv_jint(st, "writes") == w0 + 1, "not written again 500 ms after a write (writes %ld, was %ld)", lv_jint(st, "writes"), w0);
	LV_CHECK(lv_jint(st, "ticks") == (long)(lv_base + 500), "ticks %ld, want %ld", lv_jint(st, "ticks"), (long)(lv_base + 500));
	LV_CHECK(lv_ino("state.json") != ino0 && ino0 > 0, "the state file is the same file after a write (not renamed into place)");
	LV_CHECK(!lv_exists("state.json.tmp"), "state.json.tmp is left");
	free(st);

	/* frames: twelve of the AIN's functions */
	int saved_ptr = call_stack_ptr;
	struct function_call saved[12];
	memcpy(saved, call_stack, sizeof(saved));
	int fnos[12], n = 0;
	for (int f = 1; f < ain->nr_functions && n < 12; f++)
		if (ain->functions[f].name && *ain->functions[f].name)
			fnos[n++] = f;
	for (int i = 0; i < 12; i++)
		call_stack[i].fno = fnos[i];
	call_stack_ptr = 12;
	/* a message of our own in the game's encoding */
	bool gbk = game_charset_is_gbk();
	const char *native = gbk ? "say \"hi\"\\\n\t\xd6\xd0\x01" : "say \"hi\"\\\n\t\x82\xa0\x01";
	const char *escaped = gbk ? "\"say \\\"hi\\\"\\\\\\n\\t\xe4\xb8\xad\\u0001\"" : "\"say \\\"hi\\\"\\\\\\n\\t\xe3\x81\x82\\u0001\"";
	struct string *saved_msg = ain->messages[0];
	ain->messages[0] = make_string(native, strlen(native));
	if (message)
		message(0);
	/* steps that wait */
	lv_put("in.txt", "w", "key,%u,90,10\nkey,%u,91,10\nkey,%u,92,10\n", lv_base + 900000, lv_base + 900000, lv_base + 900000);
	lv_at(1000);
	lv_at(1001);
	lv_at(1500);
	st = lv_state();
	call_stack_ptr = saved_ptr;
	memcpy(call_stack, saved, sizeof(saved));
	free_string(ain->messages[0]);
	ain->messages[0] = saved_msg;
	LV_CHECK(st && lv_json_valid(st), "the state file is not valid JSON:\n%s", st ? st : "(none)");
	LV_CHECK(lv_jint(st, "depth") == 12, "depth %ld, want 12", lv_jint(st, "depth"));
	for (int i = 0; i < 12; i++) {
		char key[32];
		if (i < 8)
			snprintf(key, sizeof(key), "bottom");
		else
			snprintf(key, sizeof(key), "top");
		const char *arr = lv_jpath(st, key);
		char *u = game_to_utf8(ain->functions[fnos[i]].name, 0);
		char esc[1024], want[1200];
		lv_escape(u, esc, sizeof(esc));
		free(u);
		snprintf(want, sizeof(want), "{\"fno\":%d,\"name\":\"%s\"}", fnos[i], esc);
		LV_CHECK(arr && strstr(arr, want), "frame %d (%s) not in %s: %s", i, want, key, arr ? arr : "(none)");
	}
	const char *top = lv_jpath(st, "top");
	char first[64];
	snprintf(first, sizeof(first), "[{\"fno\":%d,", fnos[11]);
	LV_CHECK(top && !strncmp(top, first, strlen(first)), "the top frames do not start with the top one (%d): %s", fnos[11], top ? top : "");
	LV_CHECK(lv_jint(st, "message.no") == 0 && lv_jint(st, "message.count") == 1, "message no %ld count %ld, want 0 and 1",
		 lv_jint(st, "message.no"), lv_jint(st, "message.count"));
	const char *text = lv_jpath(st, "message.text");
	LV_CHECK(text && !strcmp(text, escaped), "message.text %s, want %s (%s)", text ? text : "(none)", escaped, gbk ? "GBK" : "SJIS");
	LV_CHECK(lv_jint(st, "steps.added") == 3 && lv_jint(st, "steps.started") == 0 && lv_jint(st, "steps.waiting") == 3,
		 "steps added %ld started %ld waiting %ld, want 3 0 3", lv_jint(st, "steps.added"), lv_jint(st, "steps.started"),
		 lv_jint(st, "steps.waiting"));
	const char *status = lv_jpath(st, "input_file.status");
	LV_CHECK(status && !strcmp(status, "\"reading\""), "input_file.status %s, want \"reading\"", status ? status : "(none)");
	free(st);

	/* message boxes: answered without asking, then one shown */
	setenv("XSYS4_AUTO_MSGBOX", "ok", 1);
	vm_ask(VM_ASK_OK_CANCEL, "First box\nsecond line", true);
	st = lv_state();
	LV_CHECK(lv_jint(st, "box.count") == 1, "box.count %ld after a box answered without asking, want 1", lv_jint(st, "box.count"));
	const char *ans = lv_jpath(st, "box.answer"), *btext = lv_jpath(st, "box.text"), *open = lv_jpath(st, "box.open");
	LV_CHECK(ans && !strcmp(ans, "\"ok\"") && btext && !strcmp(btext, "\"First box second line\"") && open && !strcmp(open, "false"),
		 "the box answered without asking: answer %s text %s open %s", ans ? ans : "", btext ? btext : "", open ? open : "");
	free(st);
	unsetenv("XSYS4_AUTO_MSGBOX");
	if (!config.game_name)
		config.game_name = strdup("probe game");
	vm_ask_test.show = lv_box_show;
	vm_ask_test.language = "en";
	bool r = vm_ask(VM_ASK_YES_NO, "Shown box", true);
	vm_ask_test.show = NULL;
	LV_CHECK(!r, "the shown box's answer");
	open = lv_jpath(lv_box_state, "box.open");
	btext = lv_jpath(lv_box_state, "box.text");
	LV_CHECK(open && !strcmp(open, "true") && btext && !strcmp(btext, "\"Shown box\""), "while the box was shown the state file said open %s text %s",
		 open ? open : "", btext ? btext : "");
	st = lv_state();
	ans = lv_jpath(st, "box.answer");
	open = lv_jpath(st, "box.open");
	LV_CHECK(lv_jint(st, "box.count") == 2 && ans && !strcmp(ans, "\"cancel\"") && open && !strcmp(open, "false"),
		 "after the shown box: count %ld answer %s open %s", lv_jint(st, "box.count"), ans ? ans : "", open ? open : "");
	free(st);

	/* a write that fails leaves the last state whole and warns once */
	char *before = lv_state();
	mkdir(lv_path("state.json.tmp"), 0755);
	for (uint32_t t = 2000; t <= 4000; t += 500)
		lv_at(t);
	char *after = lv_state();
	LV_CHECK(before && after && !strcmp(before, after), "the state file changed while its writes failed");
	char *log = lv_log();
	LV_CHECK(lv_count(log, "State file: cannot write") == 1, "%d warning(s) for the failed writes, want 1",
		 lv_count(log, "State file: cannot write"));
	free(log);
	rmdir(lv_path("state.json.tmp"));
	lv_at(4500);
	free(after);
	after = lv_state();
	LV_CHECK(after && strcmp(before, after) && lv_json_valid(after), "the state file was not written again once it could be");
	free(before);
	free(after);
	printf("  LI9 the state file (%s)\n", gbk ? "GBK" : "SJIS");
}

/* LI10: the variables not set, or set to nothing */
static void lv_off(bool empty)
{
	void (*message)(int) = (void (*)(int))lv_sym("input_state_message");
	void (*shot)(const char *) = (void (*)(const char *))lv_sym("input_state_shot");
	const char *(*next)(void) = (const char *(*)(void))lv_sym("input_auto_shot_next");
	bool *on = (bool *)lv_sym("input_state_on");
	if (!message || !shot || !next || !on)
		return;
	lv_put("in.txt", "w", "key,0,93,10\nshot,x\n");
	lv_log_start();
	if (!lv_start(empty ? "" : NULL, empty ? "" : NULL, "shots"))
		return;
	int p = lv_run_keys(0, 2000, 93);
	message(0);
	shot("x.png");
	setenv("XSYS4_AUTO_MSGBOX", "ok", 1);
	vm_ask(VM_ASK_OK_CANCEL, "box", true);
	LV_CHECK(p == 0 && !*on && next() == NULL, "with the switches off: %d presses, state on %d", p, *on);
	char *log = lv_log();
	LV_CHECK(!strstr(log, "Auto-input file") && !strstr(log, "State file"), "with the switches off the log says:\n%s", log);
	free(log);
	DIR *d = opendir(lv_dir);
	int files = 0;
	for (struct dirent *e; d && (e = readdir(d)); )
		files += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	if (d)
		closedir(d);
	LV_CHECK(files == 2, "%d entries in the case's directory, want 2 (in.txt, stderr.txt)", files);
	printf("  LI10 off with the variables %s\n", empty ? "set to nothing" : "not set");
}
static void lv_off_unset(void) { lv_off(false); }
static void lv_off_empty(void) { lv_off(true); }

/* LI11 */
static void lv_production(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	uint32_t T = SDL_GetTicks();
	bool appended1 = false, appended2 = false, clicked = false, keyed = false;
	while (SDL_GetTicks() < T + 1500) {
		SDL_Delay(1);
		handle_events();
		uint32_t now = SDL_GetTicks();
		if (!appended1 && now >= T + 200) {
			lv_put("in.txt", "a", "@click,100,200,210\n");
			appended1 = true;
		}
		if (!appended2 && now >= T + 700) {
			lv_put("in.txt", "a", "@key,50,94,100\n");
			appended2 = true;
		}
		int x, y;
		mouse_peek_pos(&x, &y);
		if (key_state[VK_LBUTTON] && x == 200 && y == 210)
			clicked = true;
		if (key_state[94])
			keyed = true;
	}
	LV_CHECK(clicked, "the click appended at +200 ms was not pressed at (200,210)");
	LV_CHECK(keyed, "the key appended at +700 ms was not pressed");
	LV_CHECK(au_warps == 0, "the steps warped the desktop cursor %d time(s)", au_warps);
	char *st = lv_state();
	long ticks = lv_jint(st, "ticks");
	LV_CHECK(st && lv_json_valid(st) && ticks >= (long)T + 900 && ticks <= (long)SDL_GetTicks(), "the state file's ticks %ld (now %u)", ticks,
		 SDL_GetTicks());
	LV_CHECK(lv_jint(st, "writes") >= 3, "%ld state writes in 1.5 s, want at least 3", lv_jint(st, "writes"));
	LV_CHECK(lv_jint(st, "steps.started") == 2, "steps.started %ld, want 2", lv_jint(st, "steps.started"));
	free(st);
	printf("  LI11 handle_events on SDL's clock\n");
}

/* LI12: windowless GL (as construction_fixture.inc sets it up) and a main
 * surface of 32x16 (build_probe.py's probe_main_surface_init). */
extern void probe_gl_initialize(void);
extern void probe_main_surface_init(int w, int h);
static bool lv_gl(void)
{
	CGLPixelFormatAttribute attrs[] = {
		kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
		kCGLPFAColorSize, (CGLPixelFormatAttribute)24, kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8, 0 };
	CGLPixelFormatObj pf = NULL;
	GLint npf = 0;
	CGLContextObj ctx = NULL;
	if (CGLChoosePixelFormat(attrs, &pf, &npf) || !pf || CGLCreateContext(pf, NULL, &ctx) || CGLSetCurrentContext(ctx)) {
		LV_CHECK(false, "no offscreen GL context");
		return false;
	}
	glewExperimental = GL_TRUE;
	const char *src = getenv("XS4_SRC");
	if (glewInit() != GLEW_OK || !src || chdir(src)) {
		LV_CHECK(false, "glewInit, or XS4_SRC for the shaders");
		return false;
	}
	probe_gl_initialize();
	probe_main_surface_init(32, 16);
	gfx_fill(gfx_main_surface(), 0, 0, 32, 16, 10, 200, 30);
	return true;
}

/* The width and height in a PNG's IHDR. */
static bool lv_png_size(const char *name, int *w, int *h)
{
	size_t len = 0;
	unsigned char *p = (unsigned char *)lv_slurp(lv_path(name), &len);
	bool ok = p && len > 24 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8) && !memcmp(p + 12, "IHDR", 4);
	if (ok) {
		*w = p[16] << 24 | p[17] << 16 | p[18] << 8 | p[19];
		*h = p[20] << 24 | p[21] << 16 | p[22] << 8 | p[23];
	}
	free(p);
	return ok;
}

/* gfx_swap with stdout (where NOTICE writes the "S2 shot" lines) into
 * swap-out.txt of the case's directory, appended. */
static void lv_swap(void)
{
	fflush(stdout);
	int keep = dup(1);
	int fd = open(lv_path("swap-out.txt"), O_CREAT | O_APPEND | O_WRONLY, 0644);
	if (fd >= 0) {
		dup2(fd, 1);
		close(fd);
	}
	gfx_swap();
	gfx_wait_pixels_writes();
	fflush(stdout);
	if (keep >= 0) {
		dup2(keep, 1);
		close(keep);
	}
}

static void lv_swap_shots(void)
{
	mkdir(lv_path("shots"), 0755);
	/* one periodic shot, at the first frame */
	setenv("XSYS4_SCREENSHOT_SCHEDULE", "0,1000000,1", 1);
	lv_log_start();
	if (!lv_start("in.txt", "state.json", "shots") || !lv_gl())
		return;
	lv_at(0);
	lv_put("in.txt", "w", "shot,swap_a\nshot,swap_b\n");
	lv_at(100);
	lv_swap();
	int w = 0, h = 0;
	LV_CHECK(lv_png_size("shots/swap_a.png", &w, &h) && w == 32 && h == 16, "after a frame swap_a.png is not a 32x16 PNG (%dx%d)", w, h);
	LV_CHECK(!lv_exists("shots/swap_a.png.part"), "swap_a.png.part is left");
	LV_CHECK(lv_exists("shots/xsys4_t00.png"), "the periodic shot of the frame is not there");
	LV_CHECK(!lv_exists("shots/swap_b.png"), "two shots asked for were taken in one frame");
	char *out = lv_slurp(lv_path("swap-out.txt"), NULL);
	LV_CHECK(out && strstr(out, "S2 shot xsys4_t00.png") && strstr(out, "S2 shot swap_a.png") && !strstr(out, "S2 shot swap_b.png"),
		 "the frame's output does not have the periodic shot and swap_a (only): %s", out ? out : "(none)");
	free(out);
	lv_at(600);
	char *st = lv_state();
	const char *last = lv_jpath(st, "shot.last");
	LV_CHECK(last && !strcmp(last, "\"swap_a.png\"") && lv_jint(st, "shot.count") == 2 && lv_jint(st, "shot.waiting") == 1,
		 "after a frame: shot.last %s count %ld waiting %ld, want \"swap_a.png\" 2 1", last ? last : "(none)",
		 lv_jint(st, "shot.count"), lv_jint(st, "shot.waiting"));
	free(st);
	/* a directory at swap_b.png.part: not written under its name */
	mkdir(lv_path("shots/swap_b.png.part"), 0755);
	lv_swap();
	LV_CHECK(!lv_exists("shots/swap_b.png"), "with a directory at swap_b.png.part, swap_b.png was written");
	out = lv_slurp(lv_path("swap-out.txt"), NULL);
	char *log = lv_log();
	LV_CHECK(out && strstr(out, "S2 shot swap_b.png") && strstr(log, "Shot not written") && strstr(log, "swap_b.png"),
		 "the second frame's shot: taken, and the log says it was not written");
	free(log);
	free(out);
	lv_at(1200);
	st = lv_state();
	last = lv_jpath(st, "shot.last");
	LV_CHECK(last && !strcmp(last, "\"swap_b.png\"") && lv_jint(st, "shot.count") == 3 && lv_jint(st, "shot.waiting") == 0,
		 "after the second frame: shot.last %s count %ld waiting %ld, want \"swap_b.png\" 3 0 (handed to the writer)",
		 last ? last : "(none)", lv_jint(st, "shot.count"), lv_jint(st, "shot.waiting"));
	free(st);
	printf("  LI12 shots through gfx_swap\n");
}

/* LI13 */
static void lv_warp(bool file)
{
	unsetenv("XSYS4_NO_DESKTOP_WARP");
	lv_log_start();
	if (!lv_start(file ? "in.txt" : NULL, NULL, NULL))
		return;
	mouse_set_pos(321, 234);
	int x = -1, y = -1;
	mouse_get_pos(&x, &y);
	if (file)
		LV_CHECK(au_warps == 0 && x == 321 && y == 234, "with only the input file a move of the HLLs warped the desktop cursor %d time(s); the program reads (%d,%d)",
			 au_warps, x, y);
	else
		LV_CHECK(au_warps == 1, "the control: with the switches off a move of the HLLs warped the desktop cursor %d time(s), want 1", au_warps);
	printf("  LI13 the desktop cursor (%s)\n", file ? "input file" : "switches off");
}
static void lv_warp_off(void) { lv_warp(false); }
static void lv_warp_file(void) { lv_warp(true); }

/* LI14 */
static void lv_times(void)
{
	lv_log_start();
	if (!lv_start("in.txt", "state.json", NULL))
		return;
	lv_at(0);
	lv_put("in.txt", "w", "-1,640,368\nkey,0,101,10\n@-1,10,10\nkey,0,102,10\n@key,-5,103,10;key,0,104,10\nkey,0,105,10\n");
	int p[6] = { 0 };
	bool was[6] = { false };
	for (uint32_t t = 100; t <= 900; t++) {
		lv_at(t);
		for (int k = 0; k < 5; k++) {
			if (key_state[101 + k] && !was[k])
				p[k]++;
			was[k] = key_state[101 + k];
		}
	}
	LV_CHECK(p[0] == 1 && p[1] == 1 && p[4] == 1, "the lines after the refused ones: %d %d %d presses, want 1 1 1", p[0], p[1], p[4]);
	LV_CHECK(p[2] == 0 && p[3] == 0, "a step of a refused line ran: %d %d presses", p[2], p[3]);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "refused, none of its steps taken: a negative time") == 3, "%d line(s) refused for a negative time, want 3",
		 lv_count(log, "refused, none of its steps taken: a negative time"));
	free(log);
	char *st = lv_state();
	const char *next = lv_jpath(st, "steps.next_t");
	LV_CHECK(lv_jint(st, "input_file.refused") == 3 && next && !strcmp(next, "null"), "input_file.refused %ld, steps.next_t %s; want 3 and null",
		 lv_jint(st, "input_file.refused"), next ? next : "(none)");
	free(st);
	/* near the top of the clock: '@' past its range is refused, a large time in it waits */
	uint32_t N = 4000000000u - lv_base;
	lv_at(N);
	lv_put("in.txt", "a", "@key,500000000,107,10\nkey,0,108,10\n@key,100000000,109,10\nkey,0,110,10\n");
	int p108 = 0, p107 = 0, p109 = 0, p110 = 0;
	bool w107 = false, w108 = false, w109 = false, w110 = false;
	for (uint32_t t = N + 100; t <= N + 700; t++) {
		lv_at(t);
		p107 += key_state[107] && !w107; w107 = key_state[107];
		p108 += key_state[108] && !w108; w108 = key_state[108];
		p109 += key_state[109] && !w109; w109 = key_state[109];
		p110 += key_state[110] && !w110; w110 = key_state[110];
	}
	LV_CHECK(p107 == 0 && p108 == 1, "'@' past the clock's range: %d press(es) of its step, %d of the next line's; want 0 and 1", p107, p108);
	LV_CHECK(p109 == 0 && p110 == 0, "the step 100000 s ahead or the one after it ran: %d %d", p109, p110);
	log = lv_log();
	LV_CHECK(lv_count(log, "refused, none of its steps taken: a time past the clock's range") == 1,
		 "%d line(s) refused for a time past the clock's range, want 1",
		 lv_count(log, "refused, none of its steps taken: a time past the clock's range"));
	free(log);
	lv_at(N + 1300);
	st = lv_state();
	long nt = lv_jint(st, "steps.next_t"), waiting = lv_jint(st, "steps.waiting");
	LV_CHECK(waiting == 2 && nt >= (long)(lv_base + N + 100 + 100000000u) && nt <= (long)(lv_base + N + 300 + 100000000u),
		 "steps.waiting %ld next_t %ld, want 2 and the read's time + 100000000", waiting, nt);
	LV_CHECK(lv_jint(st, "input_file.refused") == 4, "input_file.refused %ld, want 4", lv_jint(st, "input_file.refused"));
	free(st);
	printf("  LI14 times refused and waited for\n");
}

/* LI15 */
static void lv_with_seq(void)
{
	/* at 5000 ms of SDL's clock: after lv_start's own updates, before lv_base */
	lv_seq = "key,5000,95,10";
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	lv_put("in.txt", "w", "key,0,96,10\n");
	int t95 = -1, t96 = -1;
	for (uint32_t t = 0; t <= 600; t++) {
		lv_at(t);
		if (key_state[95] && t95 < 0)
			t95 = t;
		if (key_state[96] && t96 < 0)
			t96 = t;
	}
	LV_CHECK(t95 >= 0 && t96 > t95, "with XSYS4_AUTO_CLICK_SEQ: its step pressed at %d, the file's at %d; want both, the file's after", t95, t96);
	printf("  LI15 XSYS4_AUTO_CLICK_SEQ and the input file\n");
}

static void lv_with_auto_click(void)
{
	lv_auto_click = "50";
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	int clicks = 0;
	bool was = false;
	for (uint32_t t = 0; t <= 600; t++) {
		lv_at(t);
		clicks += key_state[VK_LBUTTON] && !was;
		was = key_state[VK_LBUTTON];
	}
	LV_CHECK(clicks == 0, "XSYS4_AUTO_CLICK=50 clicked %d time(s) with the input file set", clicks);
	lv_put("in.txt", "w", "click,0,5,6\n");
	for (uint32_t t = 601; t <= 900; t++) {
		lv_at(t);
		clicks += key_state[VK_LBUTTON] && !was;
		was = key_state[VK_LBUTTON];
	}
	LV_CHECK(clicks == 1, "%d click(s) after the file's click, want 1", clicks);
	printf("  LI15b XSYS4_AUTO_CLICK and the input file\n");
}

static void lv_state_alone(void)
{
	lv_log_start();
	if (!lv_start(NULL, "state.json", NULL))
		return;
	lv_at(0);
	lv_at(600);
	char *st = lv_state();
	const char *status = lv_jpath(st, "input_file.status");
	LV_CHECK(st && lv_json_valid(st) && status && !strcmp(status, "\"off\"") && lv_jint(st, "steps.added") == 0,
		 "the state file alone: %s", st ? st : "(none)");
	free(st);
	char *log = lv_log();
	LV_CHECK(!strstr(log, "Auto-input file"), "the state file alone: the log has the input file");
	free(log);
	printf("  LI15c the state file alone\n");
}

/* LI16 */
static void lv_msg_instruction(void)
{
	lv_log_start();
	if (!lv_start(NULL, "state.json", NULL))
		return;
	lv_at(0);
	if (ain->msgf > 0) {
		LV_CHECK(false, "this AIN has a msgf (%d): the case runs MSG on the path of a v14 AIN without one", ain->msgf);
		return;
	}
	/* an index past the messages: the VM takes the path that calls no script */
	int idx = ain->nr_messages + 7;
	uint8_t code[6] = { _MSG & 0xff, _MSG >> 8, idx & 0xff, (idx >> 8) & 0xff, (idx >> 16) & 0xff, (idx >> 24) & 0xff };
	uint8_t *saved_code = ain->code;
	size_t saved_size = ain->code_size, saved_ip = instr_ptr;
	ain->code = code;
	ain->code_size = sizeof(code);
	instr_ptr = 0;
	execute_instruction(_MSG);
	size_t after_ip = instr_ptr;
	ain->code = saved_code;
	ain->code_size = saved_size;
	instr_ptr = saved_ip;
	LV_CHECK(after_ip == sizeof(code), "the MSG instruction did not end where it should (%zu)", after_ip);
	lv_at(600);
	char *st = lv_state();
	const char *text = lv_jpath(st, "message.text");
	LV_CHECK(lv_jint(st, "message.count") == 1 && lv_jint(st, "message.no") == idx && text && !strcmp(text, "\"\""),
		 "after an MSG %d: message count %ld no %ld text %s; want 1, %d and \"\"", idx, lv_jint(st, "message.count"),
		 lv_jint(st, "message.no"), text ? text : "(none)", idx);
	free(st);
	printf("  LI16 an MSG instruction\n");
}

/* LI17 */
static void lv_edges(void)
{
	mkdir(lv_path("shots"), 0755);
	lv_log_start();
	if (!lv_start("in.txt", "state.json", "shots"))
		return;
	lv_at(0);
	/* there, but cannot be opened */
	lv_put("in.txt", "w", "key,0,111,10\n");
	chmod(lv_path("in.txt"), 0);
	int p = lv_run_keys(100, 700, 111);
	char *st = lv_state();
	const char *status = lv_jpath(st, "input_file.status");
	LV_CHECK(p == 0 && status && !strcmp(status, "\"cannot open\""), "a file that cannot be opened: %d presses, status %s", p,
		 status ? status : "(none)");
	free(st);
	char *log = lv_log();
	LV_CHECK(lv_count(log, "Auto-input file: cannot open") == 1, "%d warning(s) for the file that cannot be opened, want 1",
		 lv_count(log, "Auto-input file: cannot open"));
	free(log);
	chmod(lv_path("in.txt"), 0644);
	p = lv_run_keys(701, 1300, 111);
	st = lv_state();
	status = lv_jpath(st, "input_file.status");
	LV_CHECK(p == 1 && status && !strcmp(status, "\"reading\""), "once it can be opened: %d presses, status %s", p, status ? status : "(none)");
	free(st);
	/* shot names */
	lv_put("shots/pre.png.part", "w", "x");
	lv_put("in.txt", "a", "shot,XSYS4_T01\nshot\nshot,pre\nshot,fine_9\n");
	lv_at(1400);
	log = lv_log();
	LV_CHECK(strstr(log, "shot XSYS4_T01 refused: the periodic shots"), "a name that starts with XSYS4_ was not refused");
	LV_CHECK(strstr(log, "shot  refused: a name is 1 to 64 letters"), "\"shot\" alone was not refused for its name");
	LV_CHECK(strstr(log, "shot pre refused: the file is there"), "a name whose .part is there was not refused");
	LV_CHECK(strstr(log, "shot fine_9.png asked for"), "fine_9 was not asked for");
	free(log);
	printf("  LI17 a file that cannot be opened; shot names\n");
}

static void lv_long_dir(void)
{
	char dir[PATH_MAX];
	int n = snprintf(dir, sizeof(dir), "%s/", lv_dir);
	/* "<dir>/ab.png.part" fits in PATH_MAX, the 26-letter name's does not */
	memset(dir + n, 'd', PATH_MAX - 20 - n);
	dir[PATH_MAX - 20] = '\0';
	lv_shot_dir = dir;
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	lv_at(0);
	lv_put("in.txt", "w", "shot,abcdefghijklmnopqrstuvwxyz\nshot,ab\n");
	lv_at(100);
	char *log = lv_log();
	LV_CHECK(strstr(log, "shot abcdefghijklmnopqrstuvwxyz refused: the path is too long"), "a path past PATH_MAX was not refused");
	LV_CHECK(strstr(log, "shot ab.png asked for"), "a path that fits was not asked for");
	free(log);
	printf("  LI17b a path too long\n");
}

static void lv_budget(void)
{
	lv_log_start();
	if (!lv_start("in.txt", NULL, NULL))
		return;
	lv_at(0);
	FILE *f = fopen(lv_path("in.txt"), "w");
	for (int i = 0; i < 1000; i++)
		fprintf(f, "#%099d\n", i);
	fprintf(f, "key,0,112,10\n");
	fclose(f);
	int p = lv_run_keys(100, 600, 112);
	LV_CHECK(p == 1, "the step after 100000 bytes of comments: %d presses", p);
	char *log = lv_log();
	const char *a = strstr(log, "Auto-input file: read ");
	const char *b = a ? strstr(a, " to byte ") : NULL;
	long first = b ? atol(b + 9) : -1;
	int acks = lv_count(log, "Auto-input file: read ");
	LV_CHECK(first > 60000 && first <= 65536 && acks >= 2, "the first look read to byte %ld in %d look(s); want at most 65536 and more looks",
		 first, acks);
	free(log);
	printf("  LI17c at most 64 KiB a look\n");
}

/* LI18 */
static void lv_frames(void)
{
	lv_log_start();
	if (!lv_start(NULL, "state.json", NULL))
		return;
	lv_at(0);
	int fnos[70], n = 0;
	for (int f = 1; f < ain->nr_functions && n < 70; f++)
		if (ain->functions[f].name && *ain->functions[f].name)
			fnos[n++] = f;
	int saved_ptr = call_stack_ptr;
	static struct function_call saved[70];
	memcpy(saved, call_stack, sizeof(saved));
	static const int depths[2] = { 30, 70 };
	for (int d = 0; d < 2; d++) {
		for (int i = 0; i < depths[d]; i++)
			call_stack[i].fno = fnos[i];
		call_stack_ptr = depths[d];
		lv_at(600 + 600 * d);
		char *st = lv_state();
		call_stack_ptr = saved_ptr;
		memcpy(call_stack, saved, sizeof(saved));
		int want_n = depths[d] < 64 ? depths[d] : 64;
		static char want[16384];
		size_t len = snprintf(want, sizeof(want), "[");
		for (int i = 0; i < want_n; i++) {
			char *u = game_to_utf8(ain->functions[fnos[i]].name, 0);
			char esc[1024];
			lv_escape(u, esc, sizeof(esc));
			free(u);
			len += snprintf(want + len, sizeof(want) - len, "%s\"%s\"", i ? "," : "", esc);
		}
		snprintf(want + len, sizeof(want) - len, "]");
		const char *frames = lv_jpath(st, "frames");
		LV_CHECK(st && lv_json_valid(st) && lv_jint(st, "depth") == depths[d], "depth %ld, want %d", lv_jint(st, "depth"), depths[d]);
		LV_CHECK(frames && !strcmp(frames, want), "depth %d: frames are not the bottom %d names in order:\n%s\nwant\n%s", depths[d], want_n,
			 frames ? frames : "(none)", want);
		/* a frame between bottom and top: only in frames */
		char fno15[32];
		snprintf(fno15, sizeof(fno15), "{\"fno\":%d,", fnos[15]);
		const char *bottom = lv_jpath(st, "bottom"), *top = lv_jpath(st, "top");
		LV_CHECK(bottom && top && !strstr(bottom, fno15) && !strstr(top, fno15), "frame 15 is in bottom or top at depth %d", depths[d]);
		free(st);
	}
	printf("  LI18 frames\n");
}

static int test_live_input(void)
{
	void (*cases[])(void) = { lv_parse, lv_append, lv_complete, lv_files, lv_long, lv_limit, lv_ack, lv_shots, lv_shots_no_dir,
				  lv_state_case, lv_off_unset, lv_off_empty, lv_production, lv_swap_shots, lv_warp_off, lv_warp_file,
				  lv_times, lv_with_seq, lv_with_auto_click, lv_state_alone, lv_msg_instruction, lv_edges, lv_long_dir,
				  lv_budget, lv_frames };
	const char *names[] = { "LI1", "LI2", "LI3", "LI4", "LI5", "LI6", "LI7", "LI8", "LI8b", "LI9", "LI10", "LI10b", "LI11",
				"LI12", "LI13", "LI13b", "LI14", "LI15", "LI15b", "LI15c", "LI16", "LI17", "LI17b", "LI17c", "LI18" };
	int failed = 0;
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		fflush(stdout);
		fflush(stderr);
		pid_t pid = fork();
		if (pid == 0) {
			alarm(120);
			lv_failures = 0;
			lv_mkdir();
			if (!lv_failures)
				cases[i]();
			fflush(stdout);
			fflush(stderr);
			if (!lv_failures)
				lv_rm_tree(lv_dir);
			else
				printf("  (kept %s)\n", lv_dir);
			fflush(stdout);
			_exit(lv_failures ? 1 : 0);
		}
		int st = 0;
		bool ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
		printf("%s %s\n", names[i], ok ? "ok" : "FAIL");
		failed += !ok;
	}
	printf("LIVE-INPUT %s: %d of %zu cases failed\n", failed ? "FAIL" : "PASS", failed, sizeof(cases) / sizeof(cases[0]));
	return failed ? 1 : 0;
}
