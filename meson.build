project(
	'musebg',
	'c',
	version: '0.1.1',
	license: 'MIT',
	meson_version: '>=0.59.0',
	default_options: [
		'c_std=c11',
		'warning_level=2',
		'werror=false',
	],
)

cc = meson.get_compiler('c')

add_project_arguments('-D_POSIX_C_SOURCE=200809L', language: 'c')
add_project_arguments(cc.get_supported_arguments([
	'-Wno-unused-parameter',
	'-Wno-unused-result',
]), language: 'c')

wayland_client = dependency('wayland-client')
wayland_protos = dependency('wayland-protocols', version: '>=1.14')
wayland_scanner_dep = dependency('wayland-scanner', native: true)
cairo = dependency('cairo')
pangocairo = dependency('pangocairo')
gdk_pixbuf = dependency('gdk-pixbuf-2.0', required: get_option('gdk-pixbuf'))
fftw = dependency('fftw3')
libpulse = dependency('libpulse')
libpulse_simple = dependency('libpulse-simple')
threads = dependency('threads')
m = cc.find_library('m', required: false)

add_project_arguments([
	'-DHAVE_GDK_PIXBUF=@0@'.format(gdk_pixbuf.found().to_int()),
	'-DMUSEBG_VERSION="@0@"'.format(meson.project_version()),
], language: 'c')

wayland_scanner = find_program(
	wayland_scanner_dep.get_variable('wayland_scanner'),
	native: true,
)

wayland_scanner_code = generator(
	wayland_scanner,
	output: '@BASENAME@-protocol.c',
	arguments: ['private-code', '@INPUT@', '@OUTPUT@'],
)

wayland_scanner_client = generator(
	wayland_scanner,
	output: '@BASENAME@-client-protocol.h',
	arguments: ['client-header', '@INPUT@', '@OUTPUT@'],
)

wl_protocol_dir = wayland_protos.get_variable('pkgdatadir')

protos_src = []
client_protocols = [
	wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
	'protocol/wlr-layer-shell-unstable-v1.xml',
]

foreach filename : client_protocols
	protos_src += wayland_scanner_code.process(filename)
	protos_src += wayland_scanner_client.process(filename)
endforeach

sources = files(
	'src/audio.c',
	'src/config.c',
	'src/log.c',
	'src/main.c',
	'src/render.c',
	'src/sway.c',
	'src/widget.c',
	'src/wl.c',
	'src/widgets/calendar.c',
	'src/widgets/cava.c',
	'src/widgets/clock.c',
	'src/widgets/debug.c',
	'src/widgets/image.c',
	'third_party/cavacore/cavacore.c',
)

executable(
	'musebg',
	sources + protos_src,
	include_directories: ['src', 'third_party/cavacore'],
	dependencies: [
		wayland_client,
		cairo,
		pangocairo,
		gdk_pixbuf,
		fftw,
		libpulse,
		libpulse_simple,
		threads,
		m,
	],
	install: true,
)

install_data(
	'config.example.conf',
	install_dir: get_option('datadir') / 'musebg',
)

test_layout = executable(
	'test-layout',
	files('tests/test_layout.c', 'src/config.c', 'src/log.c', 'src/render.c'),
	include_directories: ['src', 'third_party/cavacore'],
	dependencies: [wayland_client, cairo, pangocairo, gdk_pixbuf, m],
)
test('layout', test_layout)

test_sway = executable(
	'test-sway',
	files('tests/test_sway.c', 'src/sway.c', 'src/log.c'),
	include_directories: ['src'],
)
test('sway', test_sway)
