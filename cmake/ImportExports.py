"""Create a module-definition file from named exports of a Windows PE DLL."""
import argparse
import pathlib
import struct


def exports(path):
    data = path.read_bytes()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise ValueError(f"Invalid PE file: {path.name}")
    section_count, = struct.unpack_from('<H', data, pe + 6)
    optional_size, = struct.unpack_from('<H', data, pe + 20)
    optional = pe + 24
    if struct.unpack_from('<H', data, optional)[0] != 0x20B:
        raise ValueError(f"Expected a 64-bit DLL: {path.name}")
    directory, = struct.unpack_from('<I', data, optional + 112)
    sections = []
    for index in range(section_count):
        offset = optional + optional_size + 40 * index
        virtual_size, address, raw_size, raw = struct.unpack_from('<IIII', data, offset + 8)
        sections.append((address, max(virtual_size, raw_size), raw))

    def file_offset(rva):
        for address, size, raw in sections:
            if address <= rva < address + size:
                return raw + rva - address
        raise ValueError(f"Invalid RVA in {path.name}")

    count, = struct.unpack_from('<I', data, file_offset(directory) + 24)
    names, = struct.unpack_from('<I', data, file_offset(directory) + 32)
    for index in range(count):
        rva, = struct.unpack_from('<I', data, file_offset(names) + index * 4)
        offset = file_offset(rva)
        yield data[offset:data.index(0, offset)].decode('ascii')


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument('dll', type=pathlib.Path)
    parser.add_argument('definition', type=pathlib.Path)
    args = parser.parse_args()
    content = '\n'.join([f'LIBRARY "{args.dll.name}"', 'EXPORTS', *exports(args.dll), ''])
    args.definition.write_text(content, encoding='ascii')


if __name__ == '__main__':
    main()
