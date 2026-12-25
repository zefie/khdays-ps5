/* From ps5-payload-dev/SDL (zlib licence, as SDL). An altered source, not part of SDL as released. */
#ifndef SDL_ps5tilemap_h_
#define SDL_ps5tilemap_h_

typedef struct PS5_Tilemap PS5_Tilemap;

size_t PS5_Tilemap_BufferSize(Uint32 width, Uint32 height);
PS5_Tilemap *PS5_Tilemap_Create(Uint32 width, Uint32 height);
void PS5_Tilemap_Blit(PS5_Tilemap *tmap, const void *pixels, int pitch, void *tiled, int buf_idx,
                      const SDL_Rect *rects, int numrects, int off_x, int off_y);
void PS5_Tilemap_Destroy(PS5_Tilemap *tmap);

#endif
