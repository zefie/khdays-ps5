/* The game's data made from the player's own ROM at the first start, as tools/extract_data.py makes it. */
#ifndef KHDAYS_ROM_IMPORT_H
#define KHDAYS_ROM_IMPORT_H

#ifdef __cplusplus
extern "C" {
#endif

/* With no extracted data in data/extracted: looks for a .nds in the working folder, checks that it is a release the
 * port knows (tools/supported_roms.json) and writes data/extracted/<hash>, showing its progress. On the PS5 it waits
 * for the file when there is none. 0: the program is to end (said on the screen and in the log); 1: go on, with the
 * data or, with no .nds, without it (khdays_rom_init then says so). */
int khdays_rom_import(void);

#ifdef __cplusplus
}
#endif

#endif
