/* Opening MAP arms only the known AZA3 CHKPTR GPS-pin patch. These checks
   identify its hook, flag-check instructions, literals and reset-copy mapping.
   Stock firmware and incompatible patches receive no RAM write. */
#ifndef FIT3_MAPPIN_H
#define FIT3_MAPPIN_H
#include "armflag.h"
#define MPI_FN static __attribute__((unused))
typedef hc_u32 (*MpiRead)(hc_u32);
typedef void (*MpiWrite)(hc_u32, hc_u32);
MPI_FN int mpi_arm(MpiRead read_word, MpiWrite write_word) {
    /* The hook is halfword-aligned; read its halves through aligned words. */
    if ((read_word(0x2c1da7b4u) >> 16) != 0xf1d4u ||
        (read_word(0x2c1da7b8u) & 0xffffu) != 0xbbfbu) return 0;
    if ((read_word(0x2c3aefb0u) & 0xffffu) != 0x4b85u ||
        (read_word(0x2c3aefb0u) >> 16) != 0x681bu ||
        read_word(0x2c3aefb4u) != 0x42934a85u) return 0;
    if (read_word(0x2c3af1c8u) != (hc_u32)ARM_FLAG_ADDR ||
        read_word(0x2c3af1ccu) != (hc_u32)ARM_MAGIC ||
        read_word(ARM_FLAG_FLASH) != 0u ||
        read_word(0x2c08005cu) != 0x2c3a03a4u ||
        read_word(0x2c080060u) != 0x200e7688u ||
        read_word(0x2c080064u) != 0x200fe2dcu) return 0;
    write_word(ARM_FLAG_ADDR, ARM_MAGIC);
    return 1;
}
#endif
