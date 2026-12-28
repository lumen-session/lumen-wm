project('lumen-wm', 'c',
  version: '3.7',
  license: 'GPL-2.0-or-later',
  meson_version: '>= 0.62',
  default_options: ['buildtype=debugoptimized', 'warning_level=2'])

# obrender (RR_) and obt (OBT_) keep their own versions for their .so files:
# bump micro and interface/binary age as libtool's -version-info expects.
rr_major = 3
rr_minor = 6
rr_micro = 35
rr_interface_age = 0
rr_binary_age = 0
obt_major = 3
obt_minor = 6
obt_micro = 5
obt_interface_age = 3
obt_binary_age = 3

rr_version = '@0@.@1@'.format(rr_major, rr_minor)
obt_version = '@0@.@1@'.format(obt_major, obt_minor)
# libtool's current:revision:age, as a Linux soname and file version
rr_current = rr_micro - rr_interface_age
rr_age = rr_binary_age - rr_interface_age
rr_soversion = rr_current - rr_age
obt_current = obt_micro - obt_interface_age
obt_age = obt_binary_age - obt_interface_age
obt_soversion = obt_current - obt_age

cc = meson.get_compiler('c')
fs = import('fs')

prefix = get_option('prefix')
bindir = get_option('bindir')
libexecdir = prefix / get_option('libexecdir')
datadir = prefix / get_option('datadir')
localedir = prefix / get_option('localedir')
configdir = prefix / get_option('sysconfdir') / 'xdg'
rcdir = configdir / 'openbox'
docdir = get_option('datadir') / 'doc' / meson.project_name()
themedir = get_option('datadir') / 'themes'
theme = 'Clearlooks'

## dependencies ##

glib = dependency('glib-2.0', version: '>= 2.28.0')
gio = dependency('gio-2.0', version: '>= 2.28.0')
xml = dependency('libxml-2.0', version: '>= 2.6.0')
pango = dependency('pango', version: '>= 1.18.0')
pangocairo = dependency('pangocairo')
cairo = dependency('cairo')
cairo_xlib = dependency('cairo-xlib')
x11 = dependency('x11')
xext = dependency('xext')
xrandr = dependency('xrandr')
xinerama = dependency('xinerama')
xau = dependency('xau')
# the core names keys by xkb keysyms (headers only)
xkbcommon = dependency('xkbcommon')
libm = cc.find_library('m', required: false)
libsn = dependency('libstartup-notification-1.0', version: '>= 0.8',
                   required: get_option('startup-notification'))
xcursor = dependency('xcursor', required: get_option('xcursor'))
imlib2 = dependency('imlib2', required: get_option('imlib2'))
librsvg = dependency('librsvg-2.0', required: get_option('librsvg'))
# the volume on the shelf, from the sound server (PipeWire's or PulseAudio's)
pulse = [dependency('libpulse', required: get_option('audio')),
         dependency('libpulse-mainloop-glib', required: get_option('audio'))]
use_audio = pulse[0].found() and pulse[1].found()
sm = dependency('sm', required: get_option('session'))
ice = dependency('ice', required: get_option('session'))
# the Wayland backend
wlroots = dependency('wlroots-0.18', version: ['>= 0.18', '< 0.19'],
                     required: get_option('wayland'))
use_wayland = wlroots.found()
if use_wayland
  wayland_server = dependency('wayland-server')
  wayland_protocols = dependency('wayland-protocols')
  pixman = dependency('pixman-1')
  # the glass, silk and dust, drawn with wlroots' own OpenGL
  gles2 = dependency('', required: false)
  if wlroots.get_variable('have_gles2_renderer', default_value: 'false') == 'true'
    gles2 = dependency('glesv2', required: false)
  endif
  libdrm = dependency('libdrm').partial_dependency(compile_args: true)
  # X11 clients, when wlroots was built with Xwayland
  use_xwayland = not get_option('xwayland').disabled() and \
    wlroots.get_variable('have_xwayland', default_value: 'false') == 'true'
  if get_option('xwayland').enabled() and not use_xwayland
    error('wlroots was built without Xwayland')
  endif
  xwayland_deps = []
  if use_xwayland
    xwayland_deps = [dependency('xcb'), dependency('xcb-icccm'),
                     dependency('xcb-ewmh').partial_dependency(compile_args: true)]
    # to tell X11 clients which monitor is the main one
    xcb_randr = dependency('xcb-randr', required: false)
    if xcb_randr.found()
      xwayland_deps += xcb_randr
      add_project_arguments('-DUSE_XCB_RANDR', language: 'c')
    endif
  endif
  wayland_scanner = find_program(
    dependency('wayland-scanner', native: true).get_variable('wayland_scanner'))
  wl_protocol_dir = wayland_protocols.get_variable('pkgdatadir')
  protocol_headers = []
  foreach p : [
      wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
      wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
      wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
      # not in wayland-protocols; vendored from wlr-protocols
      'protocols/wlr-layer-shell-unstable-v1.xml',
      'protocols/wlr-output-power-management-unstable-v1.xml',
      # Lumen's own, for the contract tests
      'protocols/lumen-state-v1.xml',
    ]
    protocol_headers += custom_target(fs.stem(p) + '-protocol.h',
      input: p, output: '@BASENAME@-protocol.h',
      command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
  endforeach
  # the code for the one no library carries
  protocol_headers += custom_target('lumen-state-v1-protocol.c',
    input: 'protocols/lumen-state-v1.xml',
    output: '@BASENAME@-protocol.c',
    command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])

  # the contract tests' Wayland driver is a client of these
  wayland_client = dependency('wayland-client', required: false)
  xkbcommon = dependency('xkbcommon', required: false)
  contract_protocols = []
  foreach p : [
      wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
      wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
      wl_protocol_dir / 'staging/xdg-activation/xdg-activation-v1.xml',
      wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
      wl_protocol_dir / 'unstable/relative-pointer/relative-pointer-unstable-v1.xml',
      'protocols/wlr-layer-shell-unstable-v1.xml',
      'protocols/lumen-state-v1.xml',
      # vendored: the virtual input wlroots offers
      'protocols/virtual-keyboard-unstable-v1.xml',
      'protocols/wlr-virtual-pointer-unstable-v1.xml',
      # vendored from wlr-protocols
      'protocols/wlr-output-management-unstable-v1.xml',
      'protocols/wlr-output-power-management-unstable-v1.xml',
      wl_protocol_dir / 'unstable/xdg-output/xdg-output-unstable-v1.xml',
      wl_protocol_dir / 'unstable/primary-selection/primary-selection-unstable-v1.xml',
      # and the screen lock and screenshots, for tests/wayland
      wl_protocol_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
      'protocols/wlr-screencopy-unstable-v1.xml',
      # and whether somebody is there
      wl_protocol_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
      wl_protocol_dir / 'unstable/idle-inhibit/idle-inhibit-unstable-v1.xml',
    ]
    contract_protocols += custom_target(fs.stem(p) + '-client-protocol.h',
      input: p, output: '@BASENAME@-client-protocol.h',
      command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
    contract_protocols += custom_target(fs.stem(p) + '-client-protocol.c',
      input: p, output: '@BASENAME@-client-protocol.c',
      command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
  endforeach

  # tests/wayland: what a sandboxed client sees
  security_protocol = []
  foreach kind : [['client-header', '-client-protocol.h'],
                  ['private-code', '-client-protocol.c']]
    security_protocol += custom_target('security-context-v1' + kind[1],
      input: wl_protocol_dir /
        'staging/security-context/security-context-v1.xml',
      output: '@BASENAME@' + kind[1],
      command: [wayland_scanner, kind[0], '@INPUT@', '@OUTPUT@'])
  endforeach
endif
# the contract tests type and click with XTest; without it they skip the
# input cases
xtst = dependency('xtst', required: false)
# XInput 2: which pointer an input came from (a second one must not move the
# user's focus)
xi = dependency('xi')

## defines (the same ones configure passed) ##

defs = [
  '-DPACKAGE_NAME="@0@"'.format(meson.project_name()),
  '-DPACKAGE_VERSION="@0@"'.format(meson.project_version()),
  '-DPACKAGE_BUGREPORT="https://github.com/lumen-session/lumen-wm/issues"',
  '-DPACKAGE="@0@"'.format(meson.project_name()),
  '-DVERSION="@0@"'.format(meson.project_version()),
  '-fno-strict-aliasing',
]
if get_option('buildtype') == 'debug'
  defs += '-DDEBUG'
else
  defs += ['-DNDEBUG', '-DG_DISABLE_ASSERT']
endif
foreach h : ['ctype.h', 'dirent.h', 'errno.h', 'fcntl.h', 'grp.h', 'locale.h',
             'pwd.h', 'signal.h', 'string.h', 'stdio.h', 'stdlib.h',
             'unistd.h', 'sys/stat.h', 'sys/select.h', 'sys/socket.h',
             'sys/time.h', 'sys/types.h', 'sys/wait.h']
  if cc.has_header(h)
    defs += '-DHAVE_@0@'.format(h.underscorify().to_upper())
  endif
endforeach
# X extensions Lumen always builds with
defs += ['-DXKB', '-DXRANDR', '-DSHAPE', '-DXINERAMA', '-DSYNC', '-DAUTH']
nls = get_option('nls')
if nls
  defs += ['-DENABLE_NLS=1', '-DHAVE_GETTEXT=1', '-DHAVE_DCGETTEXT=1']
endif
if libsn.found()
  defs += '-DUSE_LIBSN'
endif
if xcursor.found()
  defs += '-DUSE_XCURSOR=1'
endif
if imlib2.found()
  defs += '-DUSE_IMLIB2'
endif
if librsvg.found()
  defs += '-DUSE_LIBRSVG'
endif
if use_audio
  defs += '-DUSE_AUDIO'
endif
use_sm = sm.found() and ice.found()
if use_sm
  defs += '-DUSE_SM'
endif
if use_wayland
  defs += '-DUSE_WLROOTS'
  if use_xwayland
    defs += '-DUSE_XWAYLAND'
  endif
endif
add_project_arguments(defs, language: 'c')

# warning_level=2 is on for the core. These stay off: callbacks take
# parameters they do not use, `{0}`-style initializers are fine, and the
# deprecated GLib/rsvg calls need newer minimums than we support (g_memdup2
# is GLib 2.68).
add_project_arguments(cc.get_supported_arguments(
  '-Wno-unused-parameter', '-Wno-missing-field-initializers',
  '-Wno-deprecated-declarations'), language: 'c')

paths = [
  '-DLOCALEDIR="@0@"'.format(localedir),
  '-DDATADIR="@0@"'.format(datadir),
  '-DCONFIGDIR="@0@"'.format(configdir),
]

top = include_directories('.')

# like libtool: point lumen-wm at its libraries unless they are in a system
# directory
libdir = prefix / get_option('libdir')
rpath = libdir in ['/usr/lib', '/usr/lib64', '/lib', '/lib64'] or \
        libdir.startswith('/usr/lib/') ? '' : libdir

## generated headers ##

ver = configuration_data()
ver.set('OB_VERSION', meson.project_version())
ver.set('RR_MAJOR_VERSION', rr_major)
ver.set('RR_MINOR_VERSION', rr_minor)
ver.set('RR_MICRO_VERSION', rr_micro)
ver.set('OBT_MAJOR_VERSION', obt_major)
ver.set('OBT_MINOR_VERSION', obt_minor)
ver.set('OBT_MICRO_VERSION', obt_micro)
version_h = configure_file(input: 'version.h.in', output: 'version.h',
                           configuration: ver)
subdir('obt')
subdir('obrender')

## obt ##

obt_lib = library('obt',
  'obt/display.c',
  'obt/keyboard.c',
  'obt/xml.c',
  'obt/ddparse.c',
  'obt/link.c',
  'obt/paths.c',
  'obt/prop.c',
  'obt/signal.c',
  'obt/xqueue.c',
  obt_version_h,
  c_args: paths + ['-DG_LOG_DOMAIN="Obt"'],
  include_directories: top,
  dependencies: [x11, xext, xrandr, xinerama, glib, xml],
  version: '@0@.@1@.@2@'.format(obt_soversion, obt_age, obt_interface_age),
  soversion: obt_soversion,
  install: true)
obt = declare_dependency(link_with: obt_lib, include_directories: top,
                         sources: obt_version_h,
                         dependencies: [x11, glib, xml])

## obrender ##

obrender_lib = library('obrender',
  'obrender/button.c',
  'obrender/color.c',
  'obrender/font.c',
  'obrender/gradient.c',
  'obrender/image.c',
  'obrender/imagecache.c',
  'obrender/instance.c',
  'obrender/mask.c',
  'obrender/render.c',
  'obrender/theme.c',
  rr_version_h,
  c_args: ['-DG_LOG_DOMAIN="ObRender"', '-DDEFAULT_THEME="@0@"'.format(theme)],
  dependencies: [obt, pango, pangocairo, cairo, glib, xml, imlib2, librsvg],
  version: '@0@.@1@.@2@'.format(rr_soversion, rr_age, rr_interface_age),
  soversion: rr_soversion,
  install: true)
obrender = declare_dependency(link_with: obrender_lib, sources: rr_version_h,
                              dependencies: [obt, pango, pangocairo, cairo])

## lumen-wm ##

executable('lumen-wm',
  'openbox/actions/all.c',
  'openbox/actions/addremovedesktop.c',
  'openbox/actions/breakchroot.c',
  'openbox/actions/close.c',
  'openbox/actions/cyclewindows.c',
  'openbox/actions/debug.c',
  'openbox/actions/decorations.c',
  'openbox/actions/desktop.c',
  'openbox/actions/dock.c',
  'openbox/actions/dockautohide.c',
  'openbox/actions/directionalwindows.c',
  'openbox/actions/execute.c',
  'openbox/actions/exit.c',
  'openbox/actions/focus.c',
  'openbox/actions/focusfallback.c',
  'openbox/actions/focustobottom.c',
  'openbox/actions/fullscreen.c',
  'openbox/actions/growtoedge.c',
  'openbox/actions/iconify.c',
  'openbox/actions/if.c',
  'openbox/actions/kill.c',
  'openbox/actions/layer.c',
  'openbox/actions/lower.c',
  'openbox/actions/maximize.c',
  'openbox/actions/move.c',
  'openbox/actions/moverelative.c',
  'openbox/actions/moveresizeto.c',
  'openbox/actions/movetoedge.c',
  'openbox/actions/omnipresent.c',
  'openbox/actions/raise.c',
  'openbox/actions/raiselower.c',
  'openbox/actions/reconfigure.c',
  'openbox/actions/resize.c',
  'openbox/actions/resizerelative.c',
  'openbox/actions/restart.c',
  'openbox/actions/shade.c',
  'openbox/actions/shadelowerraise.c',
  'openbox/actions/showdesktop.c',
  'openbox/actions/showmenu.c',
  'openbox/actions/unfocus.c',
  'openbox/actions.c',
  'openbox/appicon.c',
  'openbox/backend.c',
  'openbox/backend-events.c',
  'openbox/backend-x11.c',
  'openbox/backend-x11-backdrop.c',
  'openbox/backend-x11-canvas.c',
  'openbox/backend-x11-devices.c',
  'openbox/backend-x11-event.c',
  'openbox/backend-x11-surface.c',
  'openbox/audio.c',
  'openbox/client.c',
  'openbox/client_list_menu.c',
  'openbox/client_list_combined_menu.c',
  'openbox/client_menu.c',
  'openbox/config.c',
  'openbox/debug.c',
  'openbox/dock.c',
  'openbox/shelf.c',
  'openbox/shelf_kitty.c',
  'openbox/appstart.c',
  'openbox/volume-panel.c',
  'openbox/mpris.c',
  'openbox/weather-details.c',
  'openbox/equalizer.c',
  'openbox/equalizer-curve.c',
  'openbox/equalizer-spectrum.c',
  'openbox/bluetooth-panel.c',
  'openbox/bluetooth.c',
  'openbox/agenda.c',
  'openbox/agenda-plan.c',
  'openbox/alarms.c',
  'openbox/calendar-panel.c',
  'openbox/compose.c',
  'openbox/network.c',
  'openbox/network-panel.c',
  'openbox/panel-common.c',
  'openbox/sysbus.c',
  'openbox/event.c',
  'openbox/focus.c',
  'openbox/focus_cycle.c',
  'openbox/focus_cycle_indicator.c',
  'openbox/focus_cycle_popup.c',
  'openbox/frame.c',
  'openbox/framerender.c',
  'openbox/grab.c',
  'openbox/group.c',
  'openbox/keyboard.c',
  'openbox/keytree.c',
  'openbox/menuframe.c',
  'openbox/menu.c',
  'openbox/mouse.c',
  'openbox/moveresize.c',
  'openbox/gtkstyle.c',
  'openbox/openbox.c',
  'openbox/paint.c',
  'openbox/ping.c',
  'openbox/place.c',
  'openbox/place_overlap.c',
  'openbox/prompt.c',
  'openbox/popup.c',
  'openbox/resist.c',
  'openbox/screen.c',
  'openbox/snap.c',
  'openbox/snap-geometry.c',
  'openbox/session.c',
  'openbox/stacking.c',
  'openbox/startupnotify.c',
  'openbox/translate.c',
  'openbox/notify.c',
  'openbox/tray.c',
  'openbox/window.c',
  version_h,
  use_wayland ? [
    'openbox/backend-wlr.c',
    'openbox/backend-wlr-canvas.c',
    'openbox/backend-wlr-constraints.c',
    'openbox/backend-wlr-cloth.c',
    'openbox/backend-wlr-effects.c',
    'openbox/backend-wlr-idle.c',
    'openbox/backend-wlr-input.c',
    'openbox/backend-wlr-layer.c',
    'openbox/backend-wlr-outputs.c',
    'openbox/backend-wlr-lock.c',
    'openbox/backend-wlr-surface.c',
    'openbox/backend-wlr-toplevels.c',
    'openbox/backend-wlr-xwayland.c',
    'openbox/backend-wlr-state.c',
    'openbox/backend-wlr-welcome.c',
    protocol_headers,
  ] : [],
  c_args: paths + ['-DG_LOG_DOMAIN="Openbox"'] +
    (use_wayland ? ['-DWLR_USE_UNSTABLE'] : []) +
    (use_wayland and gles2.found() ? ['-DHAVE_GLES2'] : []),
  dependencies: [obrender, obt, cairo_xlib, x11, xext, xi, xrandr, xinerama,
                 glib, gio, xml, xkbcommon, libm, libsn, xcursor, sm, ice] +
    (use_audio ? pulse : []) +
    (use_wayland ? [wlroots, wayland_server, pixman, libdrm, gles2,
                    xwayland_deps] : []),
  export_dynamic: true,
  install_rpath: rpath,
  install: true)

# Lumen used to be Openbox: keep "openbox" working for existing sessions,
# scripts and configs.
install_symlink('openbox', pointing_to: 'lumen-wm', install_dir: bindir)

## tools ##

executable('gdm-control', 'tools/gdm-control/gdm-control.c',
           dependencies: [xau, x11, glib], install: true)
executable('gnome-panel-control',
           'tools/gnome-panel-control/gnome-panel-control.c',
           dependencies: x11, install: true)
executable('obxprop', 'tools/obxprop/obxprop.c',
           dependencies: [glib, x11], install: true)

## tests ##

# an application with a status icon, for tests/tray/run.sh
executable('tray-item', 'tests/tray/item.c', dependencies: gio)
executable('bt-client', 'tests/shelf/bt-client.c', 'openbox/bluetooth.c',
           'openbox/sysbus.c',
           'openbox/bluetooth-panel.c', 'openbox/panel-common.c',
           include_directories: include_directories('.', 'openbox'),
           c_args: ['-DQUESTION_SECS=3', '-DRECONNECT_SECS=1'],  # for its tests
           dependencies: gio)

if use_audio
  executable('eq-client', 'tests/shelf/eq-client.c', 'openbox/audio.c',
             'openbox/panel-common.c',
             'openbox/equalizer.c', 'openbox/equalizer-curve.c',
             'openbox/equalizer-spectrum.c',
             include_directories: include_directories('.', 'openbox'),
             c_args: ['-DUSE_AUDIO'],
             dependencies: [glib, libm] + pulse)
endif

executable('alarms-client', 'tests/shelf/alarms-client.c', 'openbox/alarms.c',
           'openbox/calendar-panel.c',
           include_directories: include_directories('.', 'openbox'),
           c_args: ['-DALARMS_TEST_CLOCK=test_clock', '-DRING_SECS=3',
                    '-DRETRY_SECS=1', '-DRETRY_SLOW=8'],       # for its tests
           dependencies: [glib, gio])
executable('agenda-client', 'tests/shelf/agenda-client.c', 'openbox/agenda.c',
           'openbox/agenda-plan.c', 'openbox/alarms.c',
           'openbox/calendar-panel.c',
           include_directories: include_directories('.', 'openbox'),
           c_args: ['-DALARMS_TEST_CLOCK=test_clock', '-DAGENDA_RETRY=1',
                    '-DLOOK_SECS=1'],                      # for its tests
           dependencies: [glib, gio])
executable('net-client', 'tests/shelf/net-client.c', 'openbox/network.c',
           'openbox/sysbus.c',
           'openbox/network-panel.c', 'openbox/panel-common.c',
           include_directories: include_directories('.', 'openbox'),
           c_args: ['-DRECONNECT_SECS=1', '-DSWITCH_SECS=2'],  # for its tests
           dependencies: gio)

executable('mpris-client', 'tests/shelf/mpris-client.c', 'openbox/mpris.c',
           include_directories: include_directories('.', 'openbox'),
           dependencies: gio)

rendertest = executable('rendertest', 'obrender/test.c',
  c_args: '-DG_LOG_DOMAIN="RenderTest"',
  dependencies: [obrender, obt, glib, xml])

obt_unittests = executable('obt_unittests',
  'obt/unittest_base.c', 'obt/bsearch_unittest.c',
  c_args: paths + ['-DG_LOG_DOMAIN="Obt-Unittests"'],
  dependencies: [obt, glib],
  export_dynamic: true)
test('obt', obt_unittests)

test('cloth', executable('cloth',
  'tests/cloth/cloth.c', 'openbox/backend-wlr-cloth.c',
  c_args: '-UG_DISABLE_ASSERT',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib, libm]))

test('snap-geometry', executable('snap-geometry',
  'tests/snap/geometry.c', 'openbox/snap-geometry.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib]))

test('button-glyph', executable('button-glyph',
  'tests/buttons/glyph.c',
  include_directories: include_directories('.'),
  dependencies: [obrender, glib]))

test('weather-details', executable('weather-details',
  'tests/shelf/weather-details.c', 'openbox/weather-details.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib]))

test('volume-panel', executable('volume-panel',
  'tests/shelf/volume-panel.c', 'openbox/volume-panel.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib]))

test('equalizer-curve', executable('equalizer-curve',
  'tests/shelf/equalizer-curve.c', 'openbox/equalizer-curve.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib, libm]))

test('equalizer-spectrum', executable('equalizer-spectrum',
  'tests/shelf/equalizer-spectrum.c', 'openbox/equalizer-spectrum.c',
  'openbox/equalizer-curve.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib, libm]))

test('bluetooth-panel', executable('bluetooth-panel',
  'tests/shelf/bluetooth-panel.c', 'openbox/bluetooth-panel.c',
  'openbox/panel-common.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib]))

test('calendar-panel', executable('calendar-panel',
  'tests/shelf/calendar-panel.c', 'openbox/calendar-panel.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: glib))
test('agenda-plan', executable('agenda-plan',
  'tests/shelf/agenda-plan.c', 'openbox/agenda-plan.c',
  'openbox/calendar-panel.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: glib))
test('network-panel', executable('network-panel',
  'tests/shelf/network-panel.c', 'openbox/network-panel.c',
  'openbox/panel-common.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [glib]))

test('appstart', executable('appstart',
  'tests/shelf/appstart.c', 'openbox/appstart.c', 'openbox/appicon.c',
  include_directories: include_directories('.', 'openbox'),
  dependencies: [obrender, obt, gio]))

contract_x11 = executable('contract-x11',
  'tests/contract/contract.c',
  'tests/contract/cases.c',
  'tests/contract/driver-x11.c',
  c_args: ['-std=gnu99'] + (xtst.found() ? ['-DCT_HAVE_XTEST'] : []),
  dependencies: [xtst, xi, xext, x11])
if use_wayland and wayland_client.found() and xkbcommon.found()
  contract_wayland = executable('contract-wayland',
    'tests/contract/contract.c',
    'tests/contract/cases.c',
    'tests/contract/driver-wayland.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  executable('security-context',
    'tests/wayland/security-context.c',
    security_protocol,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('popups',
    'tests/wayland/popups.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('fades',
    'tests/wayland/fades.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  # says the opacities the Lumen under test sets, preloaded into it
  shared_module('opacities',
    'tests/wayland/opacities.c',
    name_prefix: '',
    c_args: ['-std=gnu99'],
    dependencies: cc.find_library('dl', required: false))
  executable('locker',
    'tests/wayland/locker.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('welcome',
    'tests/wayland/welcome.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('corners',
    'tests/wayland/corners.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('glass',
    'tests/wayland/glass.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('shelf',
    'tests/wayland/shelf.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('late',
    'tests/wayland/late.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('pointer',
    'tests/wayland/pointer.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  executable('repeat',
    'tests/wayland/repeat.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('activated',
    'tests/wayland/activated.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('icons',
    'tests/wayland/icons.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  executable('starting',
    'tests/wayland/starting.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, gio])
  if use_xwayland
    executable('icons-x11',
      'tests/wayland/icons-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    executable('primary',
      'tests/wayland/primary.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    executable('pointer-x11',
      'tests/wayland/pointer-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    executable('shown-x11',
      'tests/wayland/shown-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    # pictures before their windows, preloaded into the Lumen under test
    shared_module('late-x11',
      'tests/wayland/late-x11.c',
      name_prefix: '',
      c_args: ['-std=gnu99'],
      dependencies: [xwayland_deps, cc.find_library('dl', required: false)])
    executable('menu-x11',
      'tests/wayland/menu-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    executable('backdrop-x11',
      'tests/wayland/backdrop-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11])
    executable('asks-x11',
      'tests/wayland/asks-x11.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11, xkbcommon])
    executable('x11-death',
      'tests/wayland/x11-death.c',
      contract_protocols,
      c_args: ['-std=gnu99'],
      dependencies: [wayland_client, x11, xkbcommon])
  endif
  executable('outputs',
    'tests/wayland/outputs.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client])
  # monitors to plug and unplug, preloaded into the Lumen under test
  shared_module('fake-monitors',
    'tests/wayland/fake-monitors.c',
    name_prefix: '',
    c_args: ['-std=gnu99', '-DWLR_USE_UNSTABLE'],
    dependencies: [wlroots, wayland_server, pixman,
                   cc.find_library('dl', required: false)])
  executable('teardown',
    'tests/wayland/teardown.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  executable('survive',
    'tests/wayland/survive.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  executable('fake-xwayland',
    'tests/wayland/fake-xwayland.c',
    c_args: ['-std=gnu99'])
  # descriptors closed twice, preloaded into the Lumen under test
  shared_module('closes',
    'tests/wayland/closes.c',
    name_prefix: '',
    c_args: ['-std=gnu99'],
    dependencies: [cc.find_library('dl', required: false)])
  # clients without a pid, preloaded into the Lumen under test
  shared_module('no-pid',
    'tests/wayland/no-pid.c',
    name_prefix: '',
    c_args: ['-std=gnu99'],
    dependencies: [wayland_server])
  executable('seat',
    'tests/wayland/seat.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  # a session and a keyboard of its own, preloaded like the monitors
  shared_module('fake-seat',
    'tests/wayland/fake-seat.c',
    name_prefix: '',
    c_args: ['-std=gnu99', '-DWLR_USE_UNSTABLE'],
    dependencies: [wlroots, wayland_server, pixman,
                   cc.find_library('dl', required: false)])
  executable('lock',
    'tests/wayland/lock.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  executable('idle',
    'tests/wayland/idle.c',
    contract_protocols,
    c_args: ['-std=gnu99'],
    dependencies: [wayland_client, xkbcommon])
  # on a headless wlroots output, with an installed Lumen
  run_target('contract-wayland-run',
    command: ['sh', '-c', 'CONTRACT="$1" "$2" "$3"', 'sh',
              contract_wayland.full_path(),
              meson.project_source_root() / 'tests/contract/run-wayland.sh',
              prefix],
    depends: contract_wayland)
endif
# needs Xvfb, xterm and an installed Lumen: tests/contract/run.sh PREFIX
run_target('contract',
  command: ['sh', '-c', 'CONTRACT="$1" "$2" "$3"', 'sh',
            contract_x11.full_path(),
            meson.project_source_root() / 'tests/contract/run.sh', prefix],
  depends: contract_x11)

## headers and pkg-config ##

install_headers(
  'obrender/color.h',
  'obrender/font.h',
  'obrender/geom.h',
  'obrender/gradient.h',
  'obrender/image.h',
  'obrender/instance.h',
  'obrender/mask.h',
  'obrender/render.h',
  'obrender/theme.h',
  rr_version_h,
  install_dir: get_option('includedir') / 'openbox' / rr_version / 'obrender')
install_headers(
  'obt/link.h',
  'obt/display.h',
  'obt/keyboard.h',
  'obt/xml.h',
  'obt/paths.h',
  'obt/prop.h',
  'obt/signal.h',
  'obt/util.h',
  obt_version_h,
  'obt/xqueue.h',
  install_dir: get_option('includedir') / 'openbox' / obt_version / 'obt')

pc = configuration_data()
pc.set('prefix', prefix)
pc.set('exec_prefix', '${prefix}')
pc.set('libdir', '${prefix}' / get_option('libdir'))
pc.set('includedir', '${prefix}' / get_option('includedir'))
pc.set('X_CFLAGS', '')
pc.set('X_LIBS', '-lX11')
pc.set('RR_VERSION', rr_version)
pc.set('OBT_VERSION', obt_version)
pc.set('PKG_CONFIG_IMLIB', imlib2.found() ? 'imlib2' : '')
pc.set('PKG_CONFIG_LIBRSVG', librsvg.found() ? 'librsvg-2.0' : '')
foreach p : ['obrender/obrender-3.5.pc', 'obt/obt-3.5.pc']
  configure_file(input: p + '.in', output: fs.name(p), configuration: pc,
                 install_dir: get_option('libdir') / 'pkgconfig')
endforeach

## data ##

edit = configuration_data()
edit.set('version', meson.project_version())
edit.set('configdir', configdir)
edit.set('rcdir', rcdir)
edit.set('libexecdir', libexecdir)
edit.set('bindir', prefix / bindir)

foreach s : ['openbox-session', 'openbox-gnome-session', 'openbox-kde-session']
  configure_file(input: 'data/xsession' / s + '.in', output: s,
                 configuration: edit, install_dir: bindir,
                 install_mode: 'rwxr-xr-x')
endforeach
foreach d : ['openbox.desktop', 'openbox-gnome.desktop', 'openbox-kde.desktop']
  configure_file(input: 'data/xsession' / d + '.in', output: d,
                 configuration: edit,
                 install_dir: get_option('datadir') / 'xsessions')
endforeach
if use_wayland
  # the same binary, as a compositor, for display managers' Wayland list
  configure_file(input: 'data/xsession/lumen-wayland.desktop.in',
                 output: 'lumen-wayland.desktop', configuration: edit,
                 install_dir: get_option('datadir') / 'wayland-sessions')
endif
configure_file(input: 'data/autostart/autostart.in', output: 'autostart',
               configuration: edit, install_dir: rcdir,
               install_mode: 'rwxr-xr-x')
configure_file(input: 'data/autostart/openbox-autostart.in',
               output: 'openbox-autostart', configuration: edit,
               install_dir: get_option('libexecdir'),
               install_mode: 'rwxr-xr-x')
install_data('data/autostart/openbox-xdg-autostart',
             install_dir: get_option('libexecdir'),
             install_mode: 'rwxr-xr-x')
install_data('data/environment', install_dir: rcdir,
             install_mode: 'rwxr-xr-x')
install_data('data/rc.xml', 'data/menu.xml', install_dir: rcdir)
install_data('data/openbox.desktop',
             install_dir: get_option('datadir') / 'applications')
install_data('data/openbox.png',
             install_dir: get_option('datadir') / 'pixmaps')
install_data('data/gnome-wm-properties/openbox.desktop',
             install_dir: get_option('datadir') / 'gnome' / 'wm-properties')
install_data('data/gnome-session/openbox-gnome.session',
             'data/gnome-session/openbox-gnome-fallback.session',
             install_dir: get_option('datadir') / 'gnome-session' / 'sessions')
install_data('COMPLIANCE', 'README', 'AUTHORS', 'CHANGELOG',
             'COPYING', 'data/rc.xsd', 'data/menu.xsd',
             'doc/rc-mouse-focus.xml', install_dir: docdir)
install_subdir('data/xbm', install_dir: docdir)

foreach m : ['openbox', 'openbox-session', 'openbox-gnome-session',
             'openbox-kde-session', 'obxprop']
  configure_file(input: 'doc' / m + '.1.in', output: m + '.1',
                 configuration: edit,
                 install_dir: get_option('mandir') / 'man1')
endforeach

# the shelf's player
install_data('desktop/lumen-media', install_dir: bindir,
             install_mode: 'rwxr-xr-x')
if use_wayland
  # the screen lock with the look of the settings, and a session that starts
  # with it instead of with a display manager; nothing enables the service
  login = configuration_data()
  login.set('bindir', prefix / bindir)
  login.set('datadir', prefix / get_option('datadir'))
  login.set('libexecdir', prefix / get_option('libexecdir'))
  foreach f : [['desktop/lumen-swaylock.in', bindir, 'rwxr-xr-x'],
               ['data/login/lumen-login.in', bindir, 'rwxr-xr-x'],
               ['data/login/lumen-login@.service.in',
                'lib/systemd/system', 'rw-r--r--']]
    configure_file(input: f[0], output: '@BASENAME@', configuration: login,
                   install_dir: f[1], install_mode: f[2])
  endforeach
  install_data('data/login/lumen-login.pam', rename: 'lumen-login',
               install_dir: get_option('sysconfdir') / 'pam.d')
endif
if nls
  subdir('po')
endif

summary({
  'Startup notification': libsn.found(),
  'X Cursor library': xcursor.found(),
  'Session management': use_sm,
  'Wayland (wlroots)': use_wayland,
  'Xwayland': use_wayland and use_xwayland,
  'Imlib2': imlib2.found(),
  'SVG (librsvg)': librsvg.found(),
  'Translations': nls,
})
