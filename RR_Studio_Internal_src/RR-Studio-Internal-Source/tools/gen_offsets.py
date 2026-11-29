#!/usr/bin/env python3
# gen_offsets.py — regenerate robrun_offsets.h from a fresh dump.cs (Il2CppDumper).
#
# Usage:
#   python gen_offsets.py <dump.cs> <robrun_offsets.h>
#
# It reads the EXISTING header to learn the (class, field) of each RR_OFF_* macro,
# looks each field up in the new dump.cs, and rewrites the offset. RR_SF_* lines
# (static-field globals resolved by a method-ref scan, not field offsets) are kept
# unchanged — those must be re-resolved separately.
import re, sys

def parse_dump(path):
    """Return {class_name: {field_name: offset}} from an Il2CppDumper dump.cs."""
    classes = {}
    current = None
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            m = re.match(r'public\s+(?:abstract\s+|sealed\s+)?class\s+(\w+)', line)
            if m:
                current = m.group(1)
                classes.setdefault(current, {})
                continue
            if current is None:
                continue
            # field line:  <type> <name>; // 0xXX
            fm = re.search(r'([^;\s]+)\s*;\s*//\s*(0x[0-9A-Fa-f]+)\s*$', line)
            if not fm:
                continue
            name, off = fm.group(1), int(fm.group(2), 16)
            # <Property>k__BackingField -> Property
            if name.startswith('<') and '>' in name:
                name = name[1:name.index('>')]
            classes[current][name] = off
    return classes

def main():
    if len(sys.argv) < 3:
        print("usage: gen_offsets.py <dump.cs> <robrun_offsets.h> [out.h]")
        return 1
    dump_path = sys.argv[1]
    header_path = sys.argv[2]
    out_path = sys.argv[3] if len(sys.argv) > 3 else header_path

    classes = parse_dump(dump_path)
    missing = []
    changed = []

    out_lines = []
    with open(header_path, 'r', encoding='utf-8', errors='replace') as f:
        for line in f:
            # RR_OFF_XXX 0xYY  /* Class.Field */
            m = re.search(r'#define\s+(RR_OFF_\w+)\s+0x[0-9A-Fa-f]+u?\s+/\*\s*([\w]+)\.([\w]+)\s*\*/', line)
            if m:
                macro, cls, field = m.group(1), m.group(2), m.group(3)
                d = classes.get(cls, {})
                if field in d:
                    new = d[field]
                    old = int(re.search(r'0x([0-9A-Fa-f]+)', line).group(1), 16)
                    if new != old:
                        changed.append((macro, old, new))
                    # rebuild the line with aligned spacing like the original
                    out_lines.append('#define %-28s0x%Xu   /* %s.%s */\n' % (macro, new, cls, field))
                else:
                    missing.append('%s.%s' % (cls, field))
                    out_lines.append(line)
                continue
            out_lines.append(line)

    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        f.writelines(out_lines)

    print('== gen_offsets ==')
    print('fields updated : %d' % len(changed))
    for macro, old, new in changed:
        print('  %-30s 0x%X -> 0x%X' % (macro, old, new))
    if missing:
        print('NOT FOUND in dump.cs (left unchanged):')
        for m_ in missing:
            print('  ' + m_)
    print('RR_SF_* globals were left unchanged (need a separate scan).')
    return 0

if __name__ == '__main__':
    sys.exit(main())
