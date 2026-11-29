#!/usr/bin/env python3
# elf2efi.py — Convert a gnu-efi ELF shared object into an EFI runtime driver PE.
# Replaces objcopy's missing `efi-rtdrv-x86_64` target:
#   - computes SizeOfImage
#   - builds PE .reloc base-relocation table from ELF R_X86_64_RELATIVE entries
#   - drops ELF-only sections (.rela/.dynamic/.dynsym)
#   - sets Subsystem = EFI_RUNTIME_DRIVER (0x0C)
import struct, sys

def align_up(v, a):
    return (v + a - 1) & ~(a - 1)

def main():
    src = sys.argv[1] if len(sys.argv) > 1 else 'memory.so'
    dst = sys.argv[2] if len(sys.argv) > 2 else 'memory.efi'
    data = open(src, 'rb').read()

    assert data[:4] == b'\x7fELF', 'not ELF'
    assert data[4] == 2, 'not 64-bit'

    e_entry   = struct.unpack_from('<Q', data, 0x18)[0]
    e_shoff   = struct.unpack_from('<Q', data, 0x28)[0]
    e_shentsz = struct.unpack_from('<H', data, 0x3A)[0]
    e_shnum   = struct.unpack_from('<H', data, 0x3C)[0]
    e_shstr   = struct.unpack_from('<H', data, 0x3E)[0]

    secs = []
    for i in range(e_shnum):
        o = e_shoff + i * e_shentsz
        name, typ, flags, addr, off, size, link, info, align, entsize = \
            struct.unpack_from('<IIQQQQIIQQ', data, o)
        secs.append([name, typ, flags, addr, off, size, link, entsize])

    shstr_off = secs[e_shstr][4]
    shstr_size = secs[e_shstr][5]
    shstr = data[shstr_off:shstr_off + shstr_size]
    def sname(n):
        e = shstr.find(b'\0', n)
        return shstr[n:e].decode('ascii', 'replace')

    for s in secs:
        s.append(sname(s[0]))  # [8] = name string

    # find content sections
    text = next((s for s in secs if s[8] == '.text'), None)
    data_sec = next((s for s in secs if s[8] == '.data'), None)
    rodata_sec = next((s for s in secs if s[8] == '.rodata'), None)
    if text is None:
        print('ERROR: no .text section'); return 1

    print('=== ELF sections ===')
    for s in secs:
        print('  %-16s type=%-2d addr=0x%-8X off=0x%-8X size=0x%-8X' % (s[8], s[1], s[3], s[4], s[5]))

    # collect R_X86_64_RELATIVE relocations (SHT_RELA type 4)
    relocs = []
    for s in secs:
        if s[1] == 4:  # SHT_RELA
            entsize = s[7] or 24
            n = s[5] // entsize
            for i in range(n):
                r_offset, r_info, r_addend = struct.unpack_from('<QQq', data, s[4] + i * entsize)
                if (r_info & 0xffffffff) == 8:  # R_X86_64_RELATIVE
                    relocs.append(r_offset)
    relocs = sorted(set(relocs))
    print('RELATIVE relocations: %d' % len(relocs))

    # --- build PE sections ---
    SEC_ALIGN = 0x1000
    FILE_ALIGN = 0x200

    def build_sec(name, content, rva, characteristics):
        raw_size = align_up(len(content), FILE_ALIGN)
        return dict(name=name, content=content, rva=rva,
                    vsize=len(content), rawsize=raw_size, chars=characteristics)

    sections = []
    # .text at its ELF address
    text_rva = text[3] & ~(SEC_ALIGN - 1)
    if text_rva == 0: text_rva = 0x1000
    text_content = data[text[4]:text[4] + text[5]]
    sections.append(build_sec('.text', text_content, text_rva, 0x60000020))

    # .data
    if data_sec is not None and data_sec[5] > 0:
        data_content = data[data_sec[4]:data_sec[4] + data_sec[5]]
        data_rva = align_up(text_rva + text[5], SEC_ALIGN)
        sections.append(build_sec('.data', data_content, data_rva, 0xC0000040))

    # .rodata (string literals) at its ELF address — code references it by absolute address
    if rodata_sec is not None and rodata_sec[5] > 0:
        rodata_content = data[rodata_sec[4]:rodata_sec[4] + rodata_sec[5]]
        rodata_rva = rodata_sec[3] & ~(SEC_ALIGN - 1)
        sections.append(build_sec('.rodata', rodata_content, rodata_rva, 0x40000040))

    # .reloc built from relocations (placed after the last content section)
    last_rva = max(s['rva'] + s['vsize'] for s in sections)
    reloc_rva = align_up(last_rva, SEC_ALIGN)

    # group relocs by 4KB page
    pages = {}
    for r in relocs:
        page = r & ~0xFFF
        pages.setdefault(page, []).append(r & 0xFFF)
    reloc_blob = bytearray()
    for page in sorted(pages):
        offs = sorted(set(pages[page]))
        n = len(offs)
        # entries = 2 bytes each; block size must be 4-aligned
        entries_size = n * 2
        block_size = 8 + entries_size
        if block_size % 4 != 0:
            block_size += 2  # add an ABS entry for alignment
        reloc_blob += struct.pack('<II', page, block_size)
        for o in offs:
            reloc_blob += struct.pack('<H', 0xA000 | o)  # DIR64
        if block_size != 8 + n * 2:
            reloc_blob += struct.pack('<H', 0)  # padding ABS entry
    if reloc_blob:
        sections.append(build_sec('.reloc', bytes(reloc_blob), reloc_rva, 0x40000040))

    # --- compute layout ---
    num_sec = len(sections)
    opt_size = 0xF0
    # headers end at 0x188 (DOS 0x80 + PE sig 4 + COFF 20 + optional 0xF0) + num_sec*40 section headers
    size_headers = align_up(0x188 + num_sec * 40, FILE_ALIGN)
    size_image = align_up(max(s['rva'] + s['vsize'] for s in sections), SEC_ALIGN)

    # assign file offsets
    cur = size_headers
    for s in sections:
        s['rawptr'] = cur
        cur += s['rawsize']

    # --- build the PE image ---

    out = bytearray()
    # DOS header
    out += b'MZ'
    out += b'\x00' * 0x3A
    out += struct.pack('<I', 0x80)  # e_lfanew
    # DOS stub (0x40..0x80) = zeros (already: 0x40..0x80 = 0x40 bytes)
    out += b'\x00' * (0x80 - 0x40)

    # PE signature
    out += b'PE\x00\x00'
    # COFF header
    out += struct.pack('<HHIIIHH', 0x8664, num_sec, 0, 0, 0, opt_size, 0x020E)
    opt_off = len(out)
    # Optional header (PE32+)
    entry = e_entry
    out += struct.pack('<H', 0x020B)  # magic
    out += b'\x00' * (0x10 - 2)  # linker versions, sizes -> up to AddressOfEntryPoint(0x10)
    out += struct.pack('<I', entry)  # AddressOfEntryPoint
    out += struct.pack('<I', 0)  # BaseOfCode (unused for PE32+)
    out += struct.pack('<Q', 0)  # ImageBase
    out += struct.pack('<II', SEC_ALIGN, FILE_ALIGN)  # SectionAlign, FileAlign
    out += struct.pack('<HHHHHH', 0, 0, 0, 0, 0, 0)  # OS/Image versions (6 words)
    out += struct.pack('<I', 0)  # Win32VersionValue
    out += struct.pack('<II', size_image, size_headers)  # SizeOfImage, SizeOfHeaders
    out += struct.pack('<I', 0)  # CheckSum
    out += struct.pack('<H', 0x0C)  # Subsystem = EFI_RUNTIME_DRIVER
    out += struct.pack('<H', 0x0000)  # DllCharacteristics
    out += struct.pack('<QQQQ', 0, 0, 0, 0)  # stack/heap reserve/commit
    out += struct.pack('<II', 0, 16)  # loader flags, NumberOfRvaAndSizes
    out += b'\x00' * (16 * 8)  # data directories (16 entries, empty)

    assert len(out) - opt_off == opt_size, 'optional header size mismatch: %d != %d' % (len(out) - opt_off, opt_size)

    # section headers
    for s in sections:
        nm = s['name'].encode('ascii')
        nm = nm[:8] + b'\x00' * (8 - len(nm))
        out += nm
        out += struct.pack('<IIIIIIHHI', s['vsize'], s['rva'], s['rawsize'], s['rawptr'], 0, 0, 0, 0, s['chars'])

    # pad to size_headers
    while len(out) < size_headers:
        out += b'\x00'

    # section data
    for s in sections:
        while len(out) < s['rawptr']:
            out += b'\x00'
        out += s['content']
        while len(out) % FILE_ALIGN != 0:
            out += b'\x00'

    open(dst, 'wb').write(bytes(out))

    print('=== PE built ===')
    print('  entry = 0x%X' % entry)
    print('  size_image = 0x%X' % size_image)
    print('  sections:')
    for s in sections:
        print('    %-8s rva=0x%-6X vs=0x%-6X raw=0x%-6X rawptr=0x%-6X chars=0x%08X' %
              (s['name'], s['rva'], s['vsize'], s['rawsize'], s['rawptr'], s['chars']))
    print('  relocations: %d' % len(relocs))
    print('  output size: %d bytes' % len(out))
    return 0

if __name__ == '__main__':
    sys.exit(main())
