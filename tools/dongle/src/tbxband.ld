/* Band monitor on the nRF52840 Dongle (PCA10059) with Nordic's Open
 * Bootloader and no SoftDevice.
 *   0x00000..0x01000  MBR (Master Boot Record, Nordic)
 *   0x01000..0xE0000  this application
 *   0xE0000..         bootloader and its settings: must never be overlapped
 * RAM: the MBR keeps the first 8 bytes. */

MEMORY
{
  FLASH (rx) : ORIGIN = 0x1000,     LENGTH = 0xDF000
  RAM (rwx)  : ORIGIN = 0x20000008, LENGTH = 0x3FFF8
}

/* The linker refuses an image that does not fit FLASH, so nothing can be
 * placed at or above 0xE0000. build.sh checks the result again. */
INCLUDE "nrf_common.ld"
