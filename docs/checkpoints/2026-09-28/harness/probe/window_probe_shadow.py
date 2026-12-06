"""Probe-only: transform only a build_probe.py video shadow, never source.
The source still contains the real HLL, draw, viewport and window policy.
"""
import re
from pathlib import Path

SDL_NAMES = (
    'GetWindowFlags', 'SetWindowFullscreen', 'GetWindowDisplayIndex',
    'GetDisplayBounds', 'GetDisplayUsableBounds', 'GetWindowSize',
    'SetWindowSize', 'SetWindowPosition', 'GetWindowPosition',
    'GetWindowBordersSize', 'RestoreWindow', 'MinimizeWindow',
    'GL_GetDrawableSize', 'GetNumDisplayModes', 'GetDisplayMode',
    'GetDesktopDisplayMode', 'GetCurrentDisplayMode', 'SetWindowDisplayMode',
    'GL_SetSwapInterval', 'GL_GetSwapInterval', 'LoadFile',
)
HOST_NAMES = ('attach', 'detach', 'get_geometry', 'set_outer_position',
              'transitioning', 'fullscreen_call_finished', 'space_state',
              'native_transition', 'take_space_windowed', 'occluded')

# Window or display calls of video.c that are deliberately not remapped, and
# the only functions they may appear in. The probe never runs gfx_init or
# gfx_fini, and gfx_swap's SDL_GL_SwapWindow is replaced by an anchor below.
SDL_UNMAPPED = {
    'CreateWindow': ('gfx_init',), 'DestroyWindow': ('gfx_fini',),
    'SetWindowTitle': ('set_window_title',), 'GL_SwapWindow': ('gfx_swap',),
}
UNMAPPED_CALLERS = {'set_window_title': ('gfx_init',)}
WINDOWISH = re.compile(r'Window|Display|Drawable|SwapInterval|Screen|Mouse|Grab|Cursor')


def functions_of(source):
    """(line index, name of the enclosing top-level function) for each line."""
    names, current = [], None
    lines = source.split('\n')
    for i, line in enumerate(lines):
        if line.startswith('{') and i > 0:
            m = re.search(r'(\w+)\s*\([^;]*$', lines[i - 1])
            current = m.group(1) if m else None
        elif line.startswith('}'):
            names.append(current)
            current = None
            continue
        names.append(current)
    return lines, names


def check_drift(source):
    """Fail the probe build when a line of video.c names, outside the exempt
    places above, an SDL_ call with a window-like name (WINDOWISH), a
    gfx_host_ call or a set_window_title call that the shadow does not remap.
    This is a text match on single lines of video.c only. It can flag names
    that are not calls (inside /* */ comments or strings; a top-level
    prototype counts as a call from None), and it misses calls split across
    lines, calls through a macro alias, calls whose name does not look
    window-like although they take the window (SDL_GL_MakeCurrent), and every
    file other than video.c."""
    mapped = set(SDL_NAMES)
    lines, names = functions_of(source)
    bad = []
    for i, line in enumerate(lines):
        code = line.split('//')[0]
        for m in re.finditer(r'\bSDL_(\w+)\s*\(', code):
            n = m.group(1)
            if n.isupper() or n in mapped or not WINDOWISH.search(n):
                continue
            where = names[i]
            if n in SDL_UNMAPPED and where in SDL_UNMAPPED[n]:
                continue
            bad.append(f'SDL_{n} in {where} (video.c line {i + 1})')
        for m in re.finditer(r'\bgfx_host_(\w+)\s*\(', code):
            if m.group(1) not in HOST_NAMES:
                bad.append(f'gfx_host_{m.group(1)} in {names[i]} (video.c line {i + 1})')
        definition = i + 1 < len(lines) and lines[i + 1].startswith('{')
        for f, callers in UNMAPPED_CALLERS.items():
            if (re.search(r'\b' + f + r'\s*\(', code) and not definition
                    and names[i] not in callers and names[i] != f):
                bad.append(f'{f} called from {names[i]} (video.c line {i + 1})')
    if bad:
        raise SystemExit('window probe shadow: video.c calls not remapped by window_probe_shadow.py:\n  '
                         + '\n  '.join(bad))


def once(text, old, new):
    n = text.count(old)
    if n != 1:
        raise SystemExit(f'window probe shadow anchor count {n}: {old!r}')
    return text.replace(old, new, 1)

def instrument_video(source: str, here: Path) -> str:
    check_drift(source)
    # Replacement scoped strictly to gfx_swap. Abort when source drift changes
    # the boundary instead of silently testing an unconnected draw.
    a = source.index('void gfx_swap(void)\n{')
    b = source.index('\nvoid gfx_set_view(', a)
    body = source[a:b]
    body = once(body, 'glBindFramebuffer(GL_FRAMEBUFFER, 0);', 'wp_bind_present_target();')
    body = once(body, 'SDL_GL_SwapWindow(sdl.window);', 'wp_swap_window(sdl.window);')
    body = 'static void wp_bind_present_target(void);\nstatic void wp_swap_window(SDL_Window *);\n' + body
    source = source[:a] + body + source[b:]
    prefix = '#define WP_HAVE_PRESENT_SHADER 1\n' if 'static struct shader present_shader;' in source else ''
    if 'void gfx_sync_system_full_screen(void)' in source:
        prefix += '#define WP_HAVE_SYSTEM_SPACE_SYNC 1\n'
    if 'void gfx_toggle_fullscreen_at(uint32_t pressed_at)' in source:
        prefix += '#define WP_HAVE_TOGGLE_AT 1\n'
    prefix += ''.join(f'#define SDL_{n} wp_sdl_{n}\n' for n in SDL_NAMES)
    prefix += ''.join(f'#define gfx_host_{n} wp_host_{n}\n' for n in HOST_NAMES)
    tail = (here / 'window_video_shadow.inc').read_text()
    return prefix + source + '\n' + tail + '\n'
