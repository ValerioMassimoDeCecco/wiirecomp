#!/usr/bin/env python3
"""
Generatore di un modulo .REL sintetico per testare RelModuleLoader.

Il file contiene:
  - sezione 0 vuota (come nei REL reali)
  - sezione 1 .text con il prolog e una slot per ogni tipo di rilocazione
  - sezione 2 .data con i simboli bersaglio
  - sezione 3 .bss
  - import table con due liste: "questo modulo" e "main.dol"
  - tutte le rilocazioni usate dal runtime: ADDR32, ADDR24, ADDR16,
    ADDR16_LO, ADDR16_HI, ADDR16_HA, ADDR14, REL24, REL14 e le varianti
    BRTAKEN/BRNTAKEN, piu' i codici di controllo 201/202/203.

Uso: python tools/generate_test_rel.py [output.rel]
"""

import struct
import sys

MODULE_ID = 0x01020304
MAIN_DOL_ADDR = 0x80003100

# Slot nel .text (offset, valore iniziale, tipo, addend verso .data)
TEXT_SIZE = 0x100
DATA_SIZE = 0x40
BSS_SIZE = 0x100

RELOCS_SELF = [
    (0x08, 1, 0x00),   # R_PPC_ADDR32      -> .data + 0x00
    (0x0E, 4, 0x04),   # R_PPC_ADDR16_LO   -> .data + 0x04 (campo immediato a +2)
    (0x12, 6, 0x08),   # R_PPC_ADDR16_HA   -> .data + 0x08
    (0x14, 10, 0x0C),  # R_PPC_REL24       -> .data + 0x0C
    (0x1A, 201, 0x00), # R_RVL_NONE        -> controllo NOP
    (0x1A, 5, 0x10),   # R_PPC_ADDR16_HI   -> .data + 0x10
    (0x1E, 3, 0x14),   # R_PPC_ADDR16      -> .data + 0x14
    (0x20, 2, 0x18),   # R_PPC_ADDR24      -> .data + 0x18
    (0x24, 7, 0x1C),   # R_PPC_ADDR14      -> .data + 0x1C
    (0x28, 11, 0x20),  # R_PPC_REL14       -> .data + 0x20
    (0x2C, 8, 0x24),   # R_PPC_ADDR14_BRTAKEN   -> .data + 0x24
    (0x30, 9, 0x28),   # R_PPC_ADDR14_BRNTAKEN  -> .data + 0x28
    (0x34, 12, 0x2C),  # R_PPC_REL14_BRTAKEN    -> .data + 0x2C
    (0x38, 13, 0x30),  # R_PPC_REL14_BRNTAKEN   -> .data + 0x30
]

RELOCS_MAIN = [
    (0x40, 1, MAIN_DOL_ADDR),  # R_PPC_ADDR32 assoluto verso main.dol
]


def build_text():
    text = bytearray(TEXT_SIZE)
    # Prolog: li r3, 0x1234; blr
    struct.pack_into(">II", text, 0x00, 0x38601234, 0x4E800020)
    # Slot rilocati: istruzioni plausibili, il loader deve preservare l'opcode.
    struct.pack_into(">I", text, 0x08, 0x00000000)  # .long
    struct.pack_into(">I", text, 0x0C, 0x60630000)  # ori r3, r3, 0
    struct.pack_into(">I", text, 0x10, 0x3C600000)  # lis r3, 0
    struct.pack_into(">I", text, 0x14, 0x48000001)  # bl 0
    struct.pack_into(">I", text, 0x18, 0x64630000)  # oris r3, r3, 0
    struct.pack_into(">I", text, 0x1C, 0x38630000)  # addi r3, r3, 0
    struct.pack_into(">I", text, 0x20, 0x48000000)  # b 0
    struct.pack_into(">I", text, 0x24, 0x41820000)  # beq 0
    struct.pack_into(">I", text, 0x28, 0x41820000)  # beq 0
    struct.pack_into(">I", text, 0x2C, 0x41820000)  # beq 0 (BRTAKEN)
    struct.pack_into(">I", text, 0x30, 0x41A20000)  # beq 0 (BRNTAKEN, hint gia' impostato)
    struct.pack_into(">I", text, 0x34, 0x41820000)  # beq 0 (REL BRTAKEN)
    struct.pack_into(">I", text, 0x38, 0x41A20000)  # beq 0 (REL BRNTAKEN, hint gia' impostato)
    struct.pack_into(">I", text, 0x40, 0x00000000)  # .long main.dol
    return bytes(text)


def build_data():
    data = bytearray(DATA_SIZE)
    for i in range(0, DATA_SIZE, 4):
        struct.pack_into(">I", data, i, 0x11223344 + i)
    return bytes(data)


def reloc_bytes(entries, target_section):
    out = bytearray()
    out += struct.pack(">HBBI", 0x0000, 202, 1, 0)  # cambia sezione: .text
    previous = 0
    for offset, reloc_type, addend in entries:
        delta = offset - previous
        if delta < 0 or delta > 0xFFFF:
            raise ValueError("delta rilocazione fuori range")
        out += struct.pack(">HBBI", delta, reloc_type, target_section, addend)
        previous = offset
    out += struct.pack(">HBBI", 0x0000, 203, 0, 0)  # fine lista
    return bytes(out)


def build_test_rel(output_path="test_module.rel"):
    text = build_text()
    data = build_data()

    header_size = 0x40
    section_table_size = 4 * 8
    name = b"test_module\0"
    name_offset = header_size + section_table_size
    import_offset = (name_offset + len(name) + 3) & ~3
    import_size = 2 * 8

    reloc_self_offset = import_offset + import_size
    reloc_self = reloc_bytes(RELOCS_SELF, 2)
    reloc_main_offset = reloc_self_offset + len(reloc_self)
    reloc_main = reloc_bytes(RELOCS_MAIN, 0)

    text_offset = (reloc_main_offset + len(reloc_main) + 31) & ~31
    data_offset = (text_offset + len(text) + 31) & ~31
    file_size = data_offset + len(data)

    image = bytearray(file_size)

    # Header (big-endian, layout OSModuleHeader a 0x40 byte)
    struct.pack_into(">IIII", image, 0x00, MODULE_ID, 0, 0, 4)
    struct.pack_into(">IIIIIIII", image, 0x10,
                     header_size,       # sectionInfoOffset
                     name_offset,       # nameOffset
                     len(name),         # nameSize
                     3,                 # version
                     BSS_SIZE,          # bssSize
                     reloc_self_offset, # relOffset (prima lista)
                     import_offset,     # impOffset
                     import_size)       # impSize
    struct.pack_into(">BBBBIII", image, 0x30,
                     1,                 # prologSection
                     1,                 # epilogSection
                     1,                 # unresolvedSection
                     3,                 # bssSection
                     0,                 # prologOffset (inizio .text)
                     4,                 # epilogOffset (dopo il prolog)
                     0)                 # unresolvedOffset

    # Section info: sezione 0 vuota, .text eseguibile, .data, .bss (offset 0)
    struct.pack_into(">II", image, header_size + 0 * 8, 0, 0)
    struct.pack_into(">II", image, header_size + 1 * 8, text_offset | 1, TEXT_SIZE)
    struct.pack_into(">II", image, header_size + 2 * 8, data_offset, DATA_SIZE)
    struct.pack_into(">II", image, header_size + 3 * 8, 0, BSS_SIZE)

    image[name_offset:name_offset + len(name)] = name

    # Import table: questo modulo, poi main.dol
    struct.pack_into(">II", image, import_offset + 0, MODULE_ID, reloc_self_offset)
    struct.pack_into(">II", image, import_offset + 8, 0, reloc_main_offset)

    image[reloc_self_offset:reloc_self_offset + len(reloc_self)] = reloc_self
    image[reloc_main_offset:reloc_main_offset + len(reloc_main)] = reloc_main
    image[text_offset:text_offset + len(text)] = text
    image[data_offset:data_offset + len(data)] = data

    with open(output_path, "wb") as f:
        f.write(image)

    print(f"[TEST REL] Generato: {output_path}")
    print(f"           moduleId=0x{MODULE_ID:08X} text=0x{text_offset:X} data=0x{data_offset:X} "
          f"relocs={len(RELOCS_SELF) + len(RELOCS_MAIN)}")
    return output_path


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "test_module.rel"
    build_test_rel(out)
