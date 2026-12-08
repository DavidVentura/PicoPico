import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path

from cart_windows import build_target

ROOT = Path(__file__).resolve().parent.parent
RUNTIME = Path(__file__).with_name('esp_profile_runtime.h')
BOUNDARIES = (
    'rt_table_new', 'rt_tonumber_arith',
    'rt_incref_obj', 'rt_decref_obj', 'rt_rawget', 'rt_rawset', 'rt_rawlen', 'rt_std_sin', 'rt_std_cos',
    'rt_all_next', 'rt_std_add', 'rt_call', 'rt_return', 'rt_closure_static', 'rt_get', 'rt_setindex',
    'rt_next', 'rt_box_decref', 'rt_box_incref', 'rt_std_all', 'rt_std_rnd',
)


class ProfileError(ValueError):
    pass


@dataclass(frozen=True)
class BuildConfig:
    cart: str
    tag: str
    warmup_frames: int
    frames: int
    nodes: int
    cpu_mhz: int


@dataclass(frozen=True)
class Manifest:
    config: BuildConfig
    elf_sha256: str

    @classmethod
    def read(cls, path: Path):
        try:
            record = json.loads(path.read_text())
            return cls(BuildConfig(**record['config']), record['elf_sha256'])
        except (KeyError, TypeError, json.JSONDecodeError) as error:
            raise ProfileError(f'invalid profile manifest: {path}: {error}') from error


@dataclass(frozen=True)
class Node:
    index: int
    parent: int
    address: int
    cycles: int
    calls: int


@dataclass(frozen=True)
class Capture:
    tag: str
    anchor: int
    cpu_mhz: int
    frames: int
    nodes: tuple[Node, ...]


def parse_capture(text: str) -> Capture:
    header = None
    nodes = []
    complete = False
    for line in text.splitlines():
        if not line.startswith('stack '):
            continue
        if line.startswith('stack begin '):
            match = re.fullmatch(r'stack begin ([0-9a-f]{16}) ([0-9a-f]{8}) ([0-9a-f]{4}) ([0-9a-f]{8})', line)
            if header is not None or match is None:
                raise ProfileError('invalid or repeated stack capture header')
            tag, anchor, cpu_mhz, frames = match.groups()
            header = (tag, int(anchor, 16), int(cpu_mhz, 16), int(frames, 16))
            continue
        if header is None or complete:
            raise ProfileError('stack record outside capture')
        if line == 'stack end':
            complete = True
            continue
        match = re.fullmatch(r'stack ([0-9a-f]{4}) ([0-9a-f]{4}) ([0-9a-f]{8}) ([0-9a-f]{16}) ([0-9a-f]{8})', line)
        if match is None:
            raise ProfileError(f'invalid stack record: {line}')
        nodes.append(Node(*(int(field, 16) for field in match.groups())))
    if header is None or not complete or not nodes:
        raise ProfileError('capture is missing a header, nodes, or end marker')
    capture = Capture(*header, tuple(nodes))
    if capture.cpu_mhz == 0 or capture.frames == 0:
        raise ProfileError('capture clock and frame count must be positive')
    by_index = {node.index: node for node in nodes}
    if len(by_index) != len(nodes) or 0 in by_index:
        raise ProfileError('duplicate or reserved node index')
    for node in nodes:
        seen = set()
        current = node
        while True:
            if current.index in seen:
                raise ProfileError('cycle in captured call tree')
            seen.add(current.index)
            if current.calls == 0:
                raise ProfileError('call-tree node has no calls')
            if current.parent == 0:
                if current.address not in (1, 3) or current.calls != capture.frames:
                    raise ProfileError('invalid phase root or incomplete frame capture')
                break
            if current.parent not in by_index:
                raise ProfileError('missing call-tree parent')
            current = by_index[current.parent]
    roots = [node.address for node in nodes if node.parent == 0]
    if set(roots) != {1, 3} or len(roots) != 2:
        raise ProfileError('capture must contain one update root and one draw root')
    return capture


def parse_symbols(text: str) -> dict[int, str]:
    symbols = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) < 3 or parts[1] not in 'tTwW':
            continue
        try:
            address = int(parts[0], 16)
        except ValueError as error:
            raise ProfileError(f'invalid symbol address: {parts[0]}') from error
        symbols[address] = parts[2]
    if not symbols:
        raise ProfileError('ELF has no function symbols')
    return symbols


def export_capture(capture: Capture, symbols: dict[int, str], config: BuildConfig) -> tuple[dict, str]:
    if (capture.tag, capture.cpu_mhz, capture.frames) != (config.tag, config.cpu_mhz, config.frames):
        raise ProfileError('capture does not match this profiling build')
    anchors = [address for address, name in symbols.items() if name == 'profile_dispatch']
    if len(anchors) != 1:
        raise ProfileError('ELF must contain one profile_dispatch anchor')
    shift = capture.anchor - anchors[0]
    if shift < 0 or shift >= 0x10000 or shift % 0x1000:
        raise ProfileError('invalid cart mapping offset')
    names = {1: 'update', 3: 'draw'}
    for node in capture.nodes:
        if node.address in names:
            continue
        address = node.address - shift
        if address not in symbols:
            raise ProfileError(f'no function symbol for captured address {node.address:#x}')
        name = symbols[address]
        names[node.address] = name.removeprefix('profile_')
    by_index = {node.index: node for node in capture.nodes}
    paths = {}
    for node in capture.nodes:
        path = []
        current = node
        while True:
            path.append(names[current.address])
            if current.parent == 0:
                break
            current = by_index[current.parent]
        paths[node.index] = tuple(reversed(path))
    frames = list(dict.fromkeys(name for path in paths.values() for name in path))
    indices = {name: index for index, name in enumerate(frames)}
    profiles = []
    for phase in (None, 'update', 'draw'):
        selected = [node for node in capture.nodes if phase is None or paths[node.index][0] == phase]
        weights = [node.cycles / config.cpu_mhz for node in selected]
        profiles.append({
            'type': 'sampled', 'name': f'{config.cart}: {phase or "update + draw"}, {config.frames} frames; instrumented',
            'unit': 'microseconds', 'startValue': 0, 'endValue': sum(weights),
            'samples': [[indices[name] for name in paths[node.index]] for node in selected], 'weights': weights,
        })
    speedscope = {
        '$schema': 'https://www.speedscope.app/file-format-schema.json',
        'name': f'{config.cart}: cycle-counted call tree, no chronological timeline',
        'exporter': 'picopico esp_profile', 'activeProfileIndex': 0,
        'shared': {'frames': [{'name': name} for name in frames]}, 'profiles': profiles,
    }
    folded = ''.join(';'.join(paths[node.index]) + f' {node.cycles}\n' for node in capture.nodes if node.cycles)
    return speedscope, folded


def instrument_source(source: str, headers: str, config: BuildConfig) -> str:
    headers = re.sub(r'/\*.*?\*/|//[^\n]*', '', headers, flags=re.S)
    wrappers = []
    macros = []
    constructors = tuple(re.findall(r'^rt_value (rt_table_from_\w+)\(', headers, re.M))
    for name in (*BOUNDARIES, *constructors):
        if not re.search(r'\b' + name + r'\s*\(', source):
            continue
        # a helper the header defines inline is compiled into the cart, so there is no call into the runtime to time
        if re.search(r'^static inline[^;{}]*\b' + name + r'\s*\(', headers, re.M):
            continue
        prototype = re.search(r'^([\w \t*]+?)\b' + name + r'\s*\(([^;{}]*)\)\s*;', headers, re.M)
        if prototype is None:
            raise ProfileError(f'no declaration for runtime boundary {name}')
        result, args = prototype.groups()
        result = result.strip()
        parameters = []
        for parameter in ([] if args.strip() == 'void' else args.split(',')):
            match = re.search(r'(\w+)\s*$', parameter)
            if match is None:
                raise ProfileError(f'unsupported parameter declaration: {parameter}')
            parameters.append(match.group(1))
        call = ('' if result == 'void' else 'return ') + name + '(' + ', '.join(parameters) + ');'
        wrappers.append(f'static __attribute__((noinline)) {result} profile_{name}({args}) {{ {call} }}')
        macros.append(f'#define {name} profile_{name}')
    include = '#include "console_api.h"'
    entry = 'static const rt_cart cart = {run_main, has_entry, call_entry, NULL};'
    if source.count(include) != 1 or source.count(entry) != 1:
        raise ProfileError('unsupported generated cart format: console include or entry table missing')
    defines = [f'#define PROFILE_CAPTURE_TAG "{config.tag}"', f'#define PROFILE_NODE_LIMIT {config.nodes}',
               f'#define PROFILE_CPU_MHZ {config.cpu_mhz}', f'#define PROFILE_CAPTURE_FRAMES {config.frames}']
    source = source.replace(include, '\n'.join([include, *defines, '#include "esp_profile_runtime.h"', *wrappers, *macros]), 1)
    source = source.replace(entry, entry.replace('call_entry', 'profile_dispatch'), 1)
    return source + f'''
static void PROFILE_NOINSTR profile_dispatch(uint8_t entry) {{
    bool capture = profile_frame >= {config.warmup_frames} && profile_frame < {config.warmup_frames + config.frames} && entry != 0;
    if (capture) {{
        profile_enabled = true;
        profile_current = 0;
        profile_last = profile_clock();
        __cyg_profile_func_enter((void*)(entry == 3 ? 3 : 1), NULL);
    }}
    call_entry(entry);
    if (capture) {{
        __cyg_profile_func_exit((void*)(entry == 3 ? 3 : 1), NULL);
        profile_enabled = false;
        if (profile_current) rt_error("profile phase did not unwind");
    }}
    if (entry == 3 && ++profile_frame == {config.warmup_frames + config.frames}) profile_dump();
}}
'''


def parse_cpu_frequency(text: str) -> int:
    clock = re.search(r'^#define CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ (\d+)$', text, re.M)
    if clock is None or re.search(r'^#define CONFIG_PM_ENABLE\b', text, re.M):
        raise ProfileError('profiling requires a fixed CPU frequency in the firmware build config')
    frequency = int(clock.group(1))
    if frequency == 0:
        raise ProfileError('CPU frequency must be positive')
    return frequency


def build_profile(args):
    cart = args.cart
    if not re.fullmatch(r'[A-Za-z_][A-Za-z_0-9]{0,25}', cart):
        raise ProfileError('cart must be its generated ID, for example terranova')
    if args.frames <= 0 or args.warmup_frames < 0 or not 2 <= args.nodes <= 4096:
        raise ProfileError('frames must be positive, warmup nonnegative, and nodes between 2 and 4096')
    build = args.build.resolve()
    out = args.out.resolve()
    source = (build / 'generated' / 'native' / f'{cart}.c').read_text()
    cpu_mhz = parse_cpu_frequency((build / 'config' / 'sdkconfig.h').read_text())
    target = build_target(build)
    inputs = ['lua-but-worse/rt/rt.h', 'lua-but-worse/rt/slot_kinds.h', 'lua-but-worse/rt/builtins.h',
              'lua-but-worse/rt/cart.h', 'lua-but-worse/fix32.h', 'src/console_api.h', 'src/cart_assets.h',
              'esp/cart_layout.h', f'esp/cart_windows_{target}.h', 'scripts/cart_file.py', 'scripts/cart_windows.py']
    data = {name: (ROOT / name).read_bytes() for name in inputs}
    linkers = {name: (build / 'esp-idf' / 'esp' / name).read_bytes() for name in ('cart.ld', 'cart_vector.ld')}
    settings = json.dumps([cart, args.frames, args.warmup_frames, args.nodes, cpu_mhz, args.image])
    tag = hashlib.sha256(source.encode() + b''.join(data.values()) + b''.join(linkers.values()) + RUNTIME.read_bytes() + Path(__file__).read_bytes() + settings.encode()).hexdigest()[:16]
    config = BuildConfig(cart, tag, args.warmup_frames, args.frames, args.nodes, cpu_mhz)
    headers = data['lua-but-worse/rt/rt.h'].decode() + '\n' + data['src/console_api.h'].decode()
    instrumented = instrument_source(source, headers, config)
    if (out / 'profile.json').exists():
        raise ProfileError(f'output already contains a profiling build: {out}; use a new --out directory')
    out.mkdir(parents=True, exist_ok=True)
    for name, contents in data.items():
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(contents)
    shutil.copy2(RUNTIME, out / RUNTIME.name)
    for name, contents in linkers.items():
        (out / name).write_bytes(contents)
    (out / 'original.c').write_text(source)
    (out / 'profile.c').write_text(instrumented)
    toolchain = f'xtensa-{target}-elf'
    compiler = f'{toolchain}-gcc'
    commands = [
        [compiler, '-std=gnu11', '-Os', '-g', '-ffunction-sections', '-fdata-sections', '-finstrument-functions',
         '-finstrument-functions-exclude-file-list=/rt/,fix32.h', '-Ilua-but-worse/rt', '-Ilua-but-worse', '-Isrc', '-I.', '-c', 'profile.c', '-o', 'profile.o'],
        [compiler, '-nostdlib', '-nostartfiles', '-Wl,--gc-sections', '-Wl,--emit-relocs', '-Wl,-L,.', '-Wl,-T,cart.ld', 'profile.o', '-o', 'profile.elf'],
        [f'{toolchain}-objcopy', '-O', 'binary', 'profile.elf', 'profile.bin'],
        [f'{toolchain}-objcopy', '--strip-debug', 'profile.elf', 'profile-pack.elf'],
        ['python3', 'scripts/cart_file.py', '--target', target, '--elf', 'profile-pack.elf', '--image', 'profile.bin',
         '--out', f'{cart}_prof.cart'],
        [f'{toolchain}-size', 'profile.elf'],
    ]
    runner = 'import subprocess\ncommands = ' + repr(commands) + '\nfor command in commands:\n    subprocess.run(command, check=True)\n'
    (out / 'compile_profile.py').write_text(runner)
    subprocess.run(['docker', 'run', '--rm', '-v', f'{out}:/work', '-w', '/work', args.image, 'python3', 'compile_profile.py'], check=True)
    manifest = Manifest(config, hashlib.sha256((out / 'profile.elf').read_bytes()).hexdigest())
    (out / 'profile.json').write_text(json.dumps(asdict(manifest), indent=2) + '\n')
    print(f'Profiling cart: {out / (cart + "_prof.cart")}\nManifest: {out / "profile.json"}')
    print(f'Capture starts after {config.warmup_frames} draws and records {config.frames} update/draw pairs.')


def write_exports(manifest_path: Path, text: str, out: Path):
    manifest = Manifest.read(manifest_path)
    elf = manifest_path.parent / 'profile.elf'
    if hashlib.sha256(elf.read_bytes()).hexdigest() != manifest.elf_sha256:
        raise ProfileError('profiling ELF does not match its manifest')
    capture = parse_capture(text)
    symbols = parse_symbols(subprocess.check_output(['nm', '-n', str(elf)], text=True))
    speedscope, folded = export_capture(capture, symbols, manifest.config)
    out.parent.mkdir(parents=True, exist_ok=True)
    speedscope_path = Path(str(out) + '.speedscope.json')
    speedscope_path.write_text(json.dumps(speedscope, indent=2) + '\n')
    Path(str(out) + '.folded').write_text(folded)
    print(f'{len(capture.nodes)} call paths; {capture.frames} frames per phase')
    for profile in speedscope['profiles'][1:]:
        print(f'{profile["name"]}: {profile["endValue"] / capture.frames:.1f} us/frame in counters')
    print(f'npx --yes speedscope {speedscope_path}')


def capture_profile(args):
    import serial
    from esp_console import install

    manifest = Manifest.read(args.manifest)
    port = serial.Serial()
    port.port, port.baudrate, port.timeout = args.port, 115200, 0.1
    port.dtr = port.rts = True
    log = []
    with port:
        try:
            if args.perf:
                port.write(b'perf on\n')
            if args.install:
                install(port, [(args.manifest.parent / f'{manifest.config.cart}_prof.cart', f'{manifest.config.cart}_prof')], log)
                if not any(' installed at ' in line for line in log):
                    raise ProfileError('profiling cart installation failed')
            if args.start:
                port.write(b'press o\n')
            print('Select/restart the profiling cart on the console. Waiting for its capture...', flush=True)
            args.out.parent.mkdir(parents=True, exist_ok=True)
            path = Path(str(args.out) + '.log')
            deadline = time.monotonic() + args.timeout
            with path.open('w') as stream:
                stream.write(''.join(log))
                while time.monotonic() < deadline:
                    line = port.readline().decode('utf-8', 'strict')
                    if not line:
                        continue
                    stream.write(line)
                    stream.flush()
                    log.append(line)
                    print(line, end='', flush=True)
                    if line.strip() == 'stack end':
                        break
                else:
                    raise ProfileError(f'no completed capture; raw output saved to {path}. Restart the profiling cart to record again.')
        finally:
            if args.perf:
                port.write(b'perf off\n')
    write_exports(args.manifest, ''.join(log), args.out)


def main():
    parser = argparse.ArgumentParser(description='Build, capture and export optional ESP cart call-tree profiles; normal firmware is unchanged.')
    commands = parser.add_subparsers(dest='command', required=True)
    build = commands.add_parser('build', help='instrument an existing generated cart in a separate directory')
    build.add_argument('cart', help='generated cart ID, e.g. terranova')
    build.add_argument('--build', type=Path, default=ROOT / 'build')
    build.add_argument('--out', type=Path, required=True)
    build.add_argument('--warmup-frames', type=int, default=120)
    build.add_argument('--frames', type=int, default=60)
    build.add_argument('--nodes', type=int, default=256)
    build.add_argument('--image', default='espressif/idf:v6.0.1')
    capture = commands.add_parser('capture', help='receive a profiling cart capture and export it; select/restart the cart after connecting')
    capture.add_argument('--manifest', type=Path, required=True)
    capture.add_argument('--port', default='/dev/ttyUSB0')
    capture.add_argument('--install', action='store_true', help='install the profiling cart before waiting')
    capture.add_argument('--start', action='store_true', help='press O to launch the cart already selected in the cart menu')
    capture.add_argument('--perf', action='store_true', help='include console frame timings in the raw log')
    capture.add_argument('--timeout', type=float, default=120)
    capture.add_argument('--out', type=Path, required=True, help='output prefix for .log, .speedscope.json and .folded')
    export = commands.add_parser('export', help='export an existing raw call-tree log without accessing the device')
    export.add_argument('log', type=Path)
    export.add_argument('--manifest', type=Path, required=True)
    export.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.command == 'build':
            build_profile(args)
        elif args.command == 'capture':
            capture_profile(args)
        else:
            write_exports(args.manifest, args.log.read_text(), args.out)
    except (ProfileError, OSError, subprocess.CalledProcessError, UnicodeDecodeError) as error:
        parser.exit(1, f'profile: {error}\n')


if __name__ == '__main__':
    main()
