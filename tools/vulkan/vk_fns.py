#!/usr/bin/env python3
"""Turns the Vulkan registry, vk.xml, into the Vulkan backend's function tables:
ek/gpu/vulkan/ek_vk_fns.h (the tables) and ek/gpu/vulkan/ek_vk_fns.c (the functions that fill them).

Every Vulkan command the registry has, in three tables:
- ek_vk_loader_t: what needs no instance (vkCreateInstance, vkEnumerateInstance*), and vkGetInstanceProcAddr;
- ek_vk_instance_fns_t: what takes an instance or physical device, vkGetDeviceProcAddr, and every command of an
  instance extension (VK_EXT_debug_utils' vkCmd* too): drivers may not hand those out per device;
- ek_vk_device_fns_t: the rest, loaded per device with vkGetDeviceProcAddr (no loader trampoline).
Each command sits behind the #if of the Vulkan versions and extensions that bring it (as the headers declare it),
with padding in the #else, so a table's layout never changes. After loading, a core name left NULL takes the
pointer of an alias that was loaded (vkCmdBeginRendering from vkCmdBeginRenderingKHR).

The registry isn't vendored: the generated files are. After updating ek/_vendors/vulkan/ (the headers), take
registry/vk.xml from the same KhronosGroup/Vulkan-Headers tag (it must say the headers' VK_HEADER_VERSION) and run,
from the repository's root:
    python3 tools/vulkan/vk_fns.py VK_XML
    python3 tools/vulkan/vk_fns.py VK_XML --check      checks the tables against the headers' prototypes
    python3 tools/vulkan/vk_fns.py VK_XML --check DIR  ... and against volk's tables (volk.h and volk.c in DIR: a checkout of
                                                zeux/volk at the same header version; how the tables were first checked)
"""
import os, re, sys
import xml.etree.ElementTree as ET

OUT_H = 'ek/gpu/vulkan/ek_vk_fns.h'
OUT_C = 'ek/gpu/vulkan/ek_vk_fns.c'
HEADERS = 'ek/_vendors/vulkan'


def for_vulkan(element, attribute):
    api = element.get(attribute)
    return api is None or 'vulkan' in api.split(',')


def public(name):
    # The registry splits each core version into internal parts (VK_BASE_VERSION_1_0, VK_COMPUTE_VERSION_1_0, ...);
    # the headers declare them all under the version's one macro.
    return re.sub(r'^VK_(BASE|COMPUTE|GRAPHICS)_VERSION_', 'VK_VERSION_', name)


def defined(name):
    return 'defined(' + public(name) + ')'

def depends_expr(depends):
    expr = re.sub(r'[a-zA-Z0-9_]+', lambda m: defined(m.group(0)), depends).replace(',', ' || ').replace('+', ' && ')
    return '(' + expr + ')' if '||' in expr else expr


def parse(path):
    spec = ET.parse(path).getroot()
    version = None
    for t in spec.findall('types/type'):
        if t.findtext('name') == 'VK_HEADER_VERSION' and for_vulkan(t, 'api'):
            version = int(re.search(r'(\d+)\s*$', ''.join(t.itertext())).group(1))

    groups = {}  # guard -> command names, in registry order
    order = []
    instance_ext = set()

    def add(key, names):
        if key not in groups:
            groups[key] = []
            order.append(key)
        groups[key] += names

    for feature in spec.findall('feature'):
        if not for_vulkan(feature, 'api'):
            continue
        names = [c.get('name') for r in feature.findall('require') if for_vulkan(r, 'api') for c in r.findall('command')]
        add(defined(feature.get('name')), names)
    for ext in sorted(spec.findall('extensions/extension'), key=lambda e: e.get('name')):
        if not for_vulkan(ext, 'supported'):
            continue
        for req in ext.findall('require'):
            if not for_vulkan(req, 'api'):
                continue
            key = defined(ext.get('name'))
            for attr in ('feature', 'extension'):  # the registry's older way of saying depends
                if req.get(attr):
                    for i in req.get(attr).split(','):
                        key += ' && ' + defined(i)
            if req.get('depends'):
                key += ' && ' + depends_expr(req.get('depends'))
            names = [c.get('name') for c in req.findall('command')]
            add(key, names)
            if ext.get('type') == 'instance':
                instance_ext.update(names)

    # A command brought by several groups sits behind all of their guards, or-ed.
    where = {}
    for key in order:
        for name in groups[key]:
            where.setdefault(name, []).append(key)
    final, final_order = {}, []
    for key in order:
        names = [n for n in groups[key] if len(where[n]) == 1]
        if names:
            final[key] = names
            final_order.append(key)
    for name, keys in where.items():
        if len(keys) > 1:
            key = ' || '.join('(' + k + ')' for k in keys)
            if key not in final:
                final[key] = []
                final_order.append(key)
            final[key].append(name)

    commands, aliases = {}, {}
    for cmd in spec.findall('commands/command'):
        if not for_vulkan(cmd, 'api'):
            continue
        if cmd.get('alias'):
            aliases[cmd.get('name')] = cmd.get('alias')
        else:
            commands[cmd.findtext('proto/name')] = cmd
    for name, target in aliases.items():
        commands[name] = commands[target]

    types = {}
    for t in spec.findall('types/type'):
        name = t.findtext('name') or t.get('name')
        if name:
            types[name] = t

    def descends(name, base):
        if name == base:
            return True
        t = types.get(name)
        if t is None or not t.get('parent'):
            return False
        return any(descends(p, base) for p in t.get('parent').split(','))

    tables = {'loader': [], 'instance': [], 'device': []}  # (guard, [names])
    table_of = {}
    for key in final_order:
        split = {'loader': [], 'instance': [], 'device': []}
        for name in sorted(final[key]):
            if name == 'vkGetInstanceProcAddr':
                continue  # the loader's entry point, outside every guard
            first = commands[name].findtext('param/type')
            if name == 'vkGetDeviceProcAddr':
                first = 'VkInstance'
            if descends(first, 'VkDevice') and name not in instance_ext:
                which = 'device'
            elif descends(first, 'VkInstance'):
                which = 'instance'
            else:
                which = 'loader'
            split[which].append(name)
            table_of[name] = (which, key)
        for which, names in split.items():
            if names:
                tables[which].append((key, names))
    return version, tables, table_of, aliases


def field(name):
    return name[2:]  # vkCmdDraw -> CmdDraw


def struct(lines, tables, which, typename, comment, first=()):
    lines.append(comment)
    lines.append('typedef struct {')
    lines += ['  ' + f for f in first]
    for n, (key, names) in enumerate(tables[which]):
        lines.append('#if ' + key)
        lines += ['  PFN_{} {};'.format(name, field(name)) for name in names]
        lines.append('#else')
        lines.append('  PFN_vkVoidFunction pad_{}[{}];'.format(n, len(names)))
        lines.append('#endif')
    lines.append('}} {};'.format(typename))
    lines.append('')


def alias_fills(tables, table_of, aliases, which):
    out = []
    for name, target in sorted(aliases.items(), key=lambda a: (a[1], a[0])):
        if name not in table_of or target not in table_of:
            continue
        (wa, ga), (wt, gt) = table_of[name], table_of[target]
        if wa != which or wt != which:
            continue
        out.append('#if ({}) && ({})'.format(gt, ga))
        out.append('  if (!t->{0}) t->{0} = (PFN_{1})t->{2};'.format(field(target), target, field(name)))
        out.append('#endif')
    return out


def generate(version, tables, table_of, aliases):
    count = {w: sum(len(n) for _, n in tables[w]) for w in tables}
    h = ['// Generated by tools/vulkan/vk_fns.py from the Vulkan registry (vk.xml, Vulkan-Headers 1.4.{}): do not edit.'.format(version),
         '//',
         '// Every Vulkan command, in three tables the Vulkan backend keeps in its ek_gpu_t: no globals. Fields drop',
         '// the vk prefix (vk->CmdDraw). Each sits behind the #if of the versions and extensions that bring it,',
         '// padded in the #else, so a table has one layout. ek_gpu_vulkan.c opens the Vulkan loader library.',
         '#ifndef EK_VK_FNS_H',
         '#define EK_VK_FNS_H',
         '',
         '#ifndef VK_NO_PROTOTYPES',
         '  #define VK_NO_PROTOTYPES',
         '#endif',
         '#include "vulkan/vulkan.h"',
         '']
    struct(h, tables, 'loader', 'ek_vk_loader_t',
           '// What needs no instance ({} commands), and the entry point everything else comes from.'.format(count['loader']),
           ('void *library; // the Vulkan loader library, or NULL for a given vkGetInstanceProcAddr',
            'PFN_vkGetInstanceProcAddr GetInstanceProcAddr;'))
    struct(h, tables, 'instance', 'ek_vk_instance_fns_t',
           '// An instance\'s commands ({}), from vkGetInstanceProcAddr.'.format(count['instance']))
    struct(h, tables, 'device', 'ek_vk_device_fns_t',
           '// A device\'s commands ({}), from vkGetDeviceProcAddr: straight to the driver.'.format(count['device']))
    h += ['// Each fills a table: NULL for what the loader, instance or device doesn\'t have, then core names from',
          '// their aliases.',
          'void ek_vk_load_loader(ek_vk_loader_t *t, PFN_vkGetInstanceProcAddr get_instance_proc_addr);',
          'void ek_vk_load_instance(ek_vk_instance_fns_t *t, const ek_vk_loader_t *loader, VkInstance instance);',
          'void ek_vk_load_device(ek_vk_device_fns_t *t, const ek_vk_instance_fns_t *instance, VkDevice device);',
          '',
          '#endif',
          '']

    c = ['// Generated by tools/vulkan/vk_fns.py from the Vulkan registry (vk.xml, Vulkan-Headers 1.4.{}): do not edit.'.format(version),
         '// Unity fragment: ek_gpu_vulkan.c includes it.',
         '']

    def loads(which, getter, handle):
        out = []
        for key, names in tables[which]:
            out.append('#if ' + key)
            out += ['  t->{} = (PFN_{}){}({}, "{}");'.format(field(n), n, getter, handle, n) for n in names]
            out.append('#endif')
        return out

    c += ['void ek_vk_load_loader(ek_vk_loader_t *t, PFN_vkGetInstanceProcAddr get_instance_proc_addr) {',
          '  void *library = t->library;',
          '  *t = (ek_vk_loader_t){ .library = library, .GetInstanceProcAddr = get_instance_proc_addr };',
          '  PFN_vkGetInstanceProcAddr load = get_instance_proc_addr;']
    c += loads('loader', 'load', 'VK_NULL_HANDLE')
    c += alias_fills(tables, table_of, aliases, 'loader')
    c += ['}', '',
          'void ek_vk_load_instance(ek_vk_instance_fns_t *t, const ek_vk_loader_t *loader, VkInstance instance) {',
          '  *t = (ek_vk_instance_fns_t){ 0 };',
          '  PFN_vkGetInstanceProcAddr load = loader->GetInstanceProcAddr;']
    c += loads('instance', 'load', 'instance')
    c += alias_fills(tables, table_of, aliases, 'instance')
    c += ['}', '',
          'void ek_vk_load_device(ek_vk_device_fns_t *t, const ek_vk_instance_fns_t *instance, VkDevice device) {',
          '  *t = (ek_vk_device_fns_t){ 0 };',
          '  PFN_vkGetDeviceProcAddr load = instance->GetDeviceProcAddr;',
          '  if (!load) return;']
    c += loads('device', 'load', 'device')
    c += alias_fills(tables, table_of, aliases, 'device')
    c += ['}', '']
    return '\n'.join(h), '\n'.join(c)


def normalize(guard):
    return re.sub(r'\s+', ' ', guard.strip())


def check(tables, table_of, volk):
    ok = True
    # Every prototype in the headers is in a table (vkGetInstanceProcAddr is the loader's entry point).
    protos = set()
    for f in os.listdir(HEADERS):
        if f.startswith('vulkan_') and f.endswith('.h'):
            protos |= set(re.findall(r'VKAPI_CALL (vk\w+)\(', open(os.path.join(HEADERS, f)).read()))
    missing = sorted(p for p in protos if p not in table_of and p != 'vkGetInstanceProcAddr')
    extra = sorted(n for n in table_of if n not in protos)
    print('headers: {} prototypes; missing from the tables: {}; in the tables, not in the headers: {}'.format(
        len(protos), missing or 'none', len(extra)))
    ok = ok and not missing
    if volk:
        text = open(os.path.join(volk, 'volk.h')).read() + open(os.path.join(volk, 'volk.c')).read()

        def volk_block(marker):
            start = text.index('/* ' + marker + ' */')
            body = text[start:text.index('/* ' + marker + ' */', start + 1) if text.count('/* ' + marker + ' */') > 1
                        else text.index('}', start)]
            out, guard = {}, None
            for line in body.splitlines():
                m = re.match(r'#if (.*)', line)
                if m:
                    guard = normalize(m.group(1))
                m = re.search(r'PFN_(vk\w+) vk\w+;', line) or re.search(r'(vk\w+) = \(PFN_', line)
                if m:
                    out[m.group(1)] = guard
            return out

        theirs = {'instance': volk_block('VOLK_GENERATE_INSTANCE_TABLE'),
                  'device': volk_block('VOLK_GENERATE_DEVICE_TABLE'),
                  'loader': volk_block('VOLK_GENERATE_LOAD_LOADER')}
        # volk.h works with any headers, so it also asks for the extension revision that added a command
        # (&& VK_X_SPEC_VERSION >= 2). Ours are made with their headers: that revision has to be there, nothing more.
        core = open(os.path.join(HEADERS, 'vulkan_core.h')).read()

        def strip_spec(guard):
            def ok(m):
                have = re.search(r'#define ' + m.group(1) + r' +(\d+)', core)
                if not have or int(have.group(1)) < int(m.group(2)):
                    raise SystemExit('{} is below {} in our headers'.format(m.group(1), m.group(2)))
                return ''
            return re.sub(r' && (VK_\w+_SPEC_VERSION) >= (\d+)', ok, guard)

        for which in ('loader', 'instance', 'device'):
            ours = {n: normalize(g) for g, names in tables[which] for n in names}
            want = {n: strip_spec(g) for n, g in theirs[which].items()}
            only_ours = sorted(set(ours) - set(want))
            only_volk = sorted(set(want) - set(ours))
            guards = sorted(n for n in set(ours) & set(want) if ours[n] != want[n])
            print('volk {}: {} ours, {} volk; only ours {}, only volk {}, other guards {}'.format(
                which, len(ours), len(want), only_ours or 0, only_volk or 0, guards[:5] or 0))
            ok = ok and not only_ours and not only_volk and not guards
    return ok


def headers_version():
    text = open(os.path.join(HEADERS, 'vulkan_core.h')).read()
    return int(re.search(r'#define VK_HEADER_VERSION (\d+)', text).group(1))


def main():
    if len(sys.argv) < 2 or not sys.argv[1].endswith('.xml'):
        sys.exit(__doc__)
    version, tables, table_of, aliases = parse(sys.argv[1])
    if int(version) != headers_version():
        sys.exit('{} is registry {}, the headers in {} are {}: take vk.xml from the headers\' tag'.format(
            sys.argv[1], version, HEADERS, headers_version()))
    if '--check' in sys.argv:
        volk = sys.argv[sys.argv.index('--check') + 1] if len(sys.argv) > sys.argv.index('--check') + 1 else None
        sys.exit(0 if check(tables, table_of, volk) else 1)
    h, c = generate(version, tables, table_of, aliases)
    for path, text in ((OUT_H, h), (OUT_C, c)):
        with open(path, 'w') as f:
            f.write(text)
    n = sum(len(names) for w in tables for _, names in tables[w]) + 1
    print('{}, {}: {} commands from vk.xml {}'.format(OUT_H, OUT_C, n, version))


if __name__ == '__main__':
    main()
