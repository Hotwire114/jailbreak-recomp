/* Owner-disc artwork only. Independently authored; LGPL-2.1-or-later. */
#pragma once
#include <stdint.h>
#include <windows.h>
#include <wchar.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct RrArt {unsigned w,h;const uint32_t *pixels;} RrArt;
/* Artwork kinds, decoded from the owner's disc only (none is shipped). */
enum {RR_ART_BACKGROUND,RR_ART_CONTROLLER,RR_ART_RIDERS,RR_ART_TROPHY,RR_ART_CHOPPER,RR_ART_PAD,RR_ART_MUSIC,RR_ART_LOGO,RR_ART_CARD,RR_ART_BAR,RR_ART_BAR_LIT,
      RR_ART_STOPWATCH,RR_ART_WRECK,RR_ART_TAUNT,RR_ART_WARRANT,RR_ART_STONE_LOGO,RR_ART_SPORT_BIKE,RR_ART_RACE_BIKE,RR_ART_MAP,RR_ART_SKULLS,RR_ART_JAILED,
      /* Unused beta loading cards of FSLOAD.TCM (UNUSED-CONTENT.md 1b): the demo
         courses 32-37 and race 31's old-style route map. */
      RR_ART_MEADOWS,RR_ART_COUNTRYSIDE,RR_ART_ALPINE,RR_ART_RASH_CITY,RR_ART_CACTUS_HILLS,RR_ART_COAST,RR_ART_BETA_MAP,
      /* More of the game's own art (FE .STR frames): the six Jail Break riders and a
         gang, the cops and cells of the busted screens, Spaz's story, a mugshot. */
      RR_ART_SWITCH,RR_ART_STACKS,RR_ART_BRICK,RR_ART_CHOPS,RR_ART_KAT,RR_ART_DRU,RR_ART_GANG,
      RR_ART_COP,RR_ART_DONUT_COP,RR_ART_LADY_COP,RR_ART_HELMET_COP,RR_ART_CAGED,RR_ART_GRABBED,
      RR_ART_FREE_SPAZ,RR_ART_SPAZ_CALL,RR_ART_SPAZ_ESCORT,RR_ART_SPAZ_BAR,RR_ART_MUGSHOT,
      /* FEMISC.PSH: the weapons in the game's order (0-8) and the glow behind a super weapon, 46x32, 0xAARRGGBB. */
      RR_ART_WEAPON,RR_ART_WEAPON_LAST=RR_ART_WEAPON+8,RR_ART_HALO,RR_ART_COUNT};
/* Validates the supported executable before decoding any artwork. */
int rr_art_open(const wchar_t *disc);
/* Also read the rider and bike models (rr_look_preview3d) at the next rr_art_open. */
void rr_art_want_models(int on);
const RrArt *rr_art_get(int kind);
void rr_art_close(void);
int rr_owner_voice_next(const wchar_t *disc,int current,int seat);
/* The owner's taunt catalogue (DATA/AUDTAUNT.STR), read once after validating the executable. */
const unsigned char *rr_owner_taunts(const wchar_t *disc,unsigned *size);
/* Taunt voice characters (launcher.ini [audio] voice1/voice2; 0 = original). */
const char *rr_voice_name(int voice);
/* The first voice with the same character (rider names that share one voice). */
int rr_voice_canonical(int voice);
int rr_voice_role(int voice,int seat,unsigned *kind,unsigned *variant);
int rr_voice_next_role(const unsigned char *catalogue,unsigned size,int current,int seat,int step);
int rr_owner_voice_step(const wchar_t *disc,int current,int seat,int step);
/* Voice preview: the n-th catalogue clip of a voice character (wrapping over the
 * sets that hold it). adpcm points into the catalogue; attr = the clip's three
 * attribute words (attr[1] >> 16 = ADSR1, attr[2] & 0xFFFF = ADSR2, attr[2] >> 16 = pitch). */
int rr_voice_clip(const unsigned char *catalogue,unsigned size,int voice,int seat,unsigned n,const unsigned char **adpcm,unsigned *bytes,uint32_t attr[3]);
/* PS1 SPU ADPCM to 16-bit PCM, up to the end-flag frame; returns samples written. */
unsigned rr_adpcm_decode(const unsigned char *adpcm,unsigned bytes,short *out,unsigned cap);
/* The race soundtrack (/DATA/ALBUM.ALB, owner's disc): bytes from offset; 0 = unavailable. */
unsigned rr_owner_album_read(const wchar_t *disc,unsigned offset,unsigned char *out,unsigned n);
/* Rider look presets (launcher.ini [riders] paint1/2, tag1/2, outfit1/2, colour1/2; 0 = original).
 * kind: 0 bike paint, 1 name tag colour, 2 rider outfit, 3 rider colours. */
enum {RR_LOOK_PAINT,RR_LOOK_TAG,RR_LOOK_OUTFIT,RR_LOOK_COLOUR,RR_LOOK_KINDS};
/* Game-only kinds after those four (the launcher's page and the online
 * exchange keep the first four): the rider's colours by part ([riders]
 * jacket1/2, trousers1/2, gloves1/2, boots1/2, helmet1/2), who the HUD bar
 * colours are for (barsfor1/2: 0 just the player, 1 everyone on the HUD) and
 * the health and bike bars' colour for each of the game's four bar states
 * (lifefull1/2 .. bikeflash1/2; RR_BAR_FULL..RR_BAR_FLASH). */
enum {RR_LOOK_JACKET=RR_LOOK_KINDS,RR_LOOK_TROUSERS,RR_LOOK_GLOVES,RR_LOOK_BOOTS,RR_LOOK_HELMET,RR_LOOK_SKIN,
      RR_LOOK_JACKET2,RR_LOOK_TROUSERS2,RR_LOOK_HELMET2,   /* the pattern on the jacket, trousers and helmet (jacketpat1/2 ..; owner, 22 Dec) */
      RR_LOOK_BARS_FOR,
      RR_LOOK_LIFE_FULL,RR_LOOK_LIFE_MID,RR_LOOK_LIFE_LOW,RR_LOOK_LIFE_FLASH,RR_LOOK_BIKE_FULL,RR_LOOK_BIKE_MID,RR_LOOK_BIKE_LOW,RR_LOOK_BIKE_FLASH,RR_LOOK_ALL};
#define RR_LOOK_OUTFIT_COLOURS (RR_LOOK_HELMET2-RR_LOOK_JACKET+1)   /* these nine go to the other PC online */
#define RR_LOOK_PARTS 5   /* the parts by area of the outfit (jacket..helmet); RR_LOOK_SKIN (skin1/2) is the skin's colour band */
/* The race HUD's bar states (the race overlay, 0x80060EE0 and on): full at
 * 97 and up (green), middle 65-96 (yellow), low 33-64 (red), and below 33 the
 * red bar flashes on and off with the game's warning. */
enum {RR_BAR_FULL,RR_BAR_MID,RR_BAR_LOW,RR_BAR_FLASH,RR_BAR_STATES};
#define RR_LOOK_BAR(bar,state) (RR_LOOK_LIFE_FULL+(bar)*RR_BAR_STATES+(state))   /* bar 0 health, 1 bike */
int rr_look_count(int kind);
const char *rr_look_name(int kind,int value);
/* The next choice d (+1 / -1) steps to, past copies the list hides (Colours:
 * three of the game's spare palettes are exact copies of others). */
int rr_look_step(int kind,int value,int d);
/* A HUD bar state's colour, 0xRRGGBB: the choice's, or the game's own for that
 * state (Original, value 0). */
uint32_t rr_bar_rgb(int value,int state);
/* A fade choice (its left and right colours, 0xRRGGBB): 1, else 0 (one colour). */
int rr_bar_fade(int value,uint32_t*left,uint32_t*right);
/* A part colour, 0xRRGGBB; -1 = original. */
int rr_part_rgb(int value);
/* Colour rows (part colours, bar states) also take a colour of the player's own
 * from the colour wheel: RR_LOOK_CUSTOM | 0xRRGGBB, named "Custom". */
#define RR_LOOK_CUSTOM 0x1000000
int rr_look_is_colour(int kind);
int rr_look_valid(int kind,int value);   /* a value the kind can hold (launcher.ini) */
int rr_paint_hue(int value);          /* degrees, -1 = original or a scheme */
int rr_paint_scheme(int value);       /* one of the game's bike paint schemes: its race palette slot, else -1 */
uint32_t rr_tag_rgb(int value);       /* 0xRRGGBB, 0 = original */
/* An outfit's race model table entry, texture set, the rank's palette slot and a
 * rider profile id of that rank (whose build is used when one is in the race); 0 = original. */
int rr_outfit_look(int value,int *model,int *set,int *slot,int *profile);
/* Spaz's outfit (outfit set RR_SPAZ_SET): his 128x60 jumpsuit sheet (LECT 151 of
 * the Jail Break textures, Kaffe Boys body) and its 128 colours, from the
 * owner's disc. Returns 0 when the disc or the texture is not available. */
#define RR_SPAZ_SET 99
#define RR_SPAZ_TEXTURE 151
/* The showroom's bikes, from the player's disc: rank 0 grunt, 1 lieutenant, 2 captain; kind 0 cruiser, 1 sport, 2 police;
 * sheet 0 / 1. tex: 128x60, 8 bit. geo: the most detailed mesh as the file has it (DOD3, its DPD3s, BBD3). */
int rr_showroom_bike(const wchar_t *disc,int rank,int kind,int sheet,const unsigned char **tex,const unsigned char **geo,unsigned *geo_size);
int rr_spaz_look(const wchar_t *disc,const unsigned char **tex,const uint16_t **pal);
int rr_colour_slot(int value);        /* the race palette slot (0-28) copied to the player, -1 = original (and Custom), RR_BUILTIN_SLOT = built-in */
/* Colours "Custom": the outfit's own colours, then the part and skin rows on
 * top. Any other Colours choice is a whole preset and the part rows are not used. */
int rr_colour_custom(int value);
/* "White and red": the 128 colours every rider texture (LECT 1-4, 51, 52, 56)
 * carries at +0x2C, which no rider wears (races use PBNK slots). From the
 * owner's disc like Spaz's; 0 when unavailable. */
#define RR_BUILTIN_SLOT 200
int rr_builtin_colours(const wchar_t *disc,const uint16_t **pal);
/* Jail Break's six characters in their own rider colours (128): 0 Switch, 1 Stacks, 2 Brick, 3 Chops, 4 Kat, 5 Dru. */
int rr_alias_colours(const wchar_t *disc,int who,const uint16_t **pal);
/* Road Rash 3D gang riders (outfit set RR_RR3D_SET; rr3d_riders.h): read and
 * converted from the player's own Road Rash 3D (USA) disc (launcher.ini
 * [rr3d] disc), never shipped. The outfits are listed only while that disc is
 * in use and valid. A look: its 128x60 8-bit sheet and 128 colours, and its
 * model as one block (size bytes) whose relocs words get the block's address
 * added; the LOD array (lods x {DOD3, DPD3 array, BBD3}) is at lod_array. */
#define RR_RR3D_SET 98
#define RR_RR3D_LOOKS 12
#define RR3D_MODEL_ID 3000u      /* race model table id (Jailbreak's are 100-800) */
#define RR3D_TEXTURE_ID 243u     /* texture table id (entry 19), DOD3 +0x1C */
typedef struct RrRr3dLook {const signed char *partmap;const uint16_t (*use)[128];const unsigned char (*skin)[128];const unsigned char *tex;const uint16_t *pal;const unsigned char *model;unsigned size;const uint32_t *relocs;unsigned nrelocs,lod_array,lods;} RrRr3dLook;
int rr_rr3d_check(const wchar_t *disc);   /* 1 = Road Rash 3D (USA), checked like the main disc */
void rr_rr3d_use(const wchar_t *disc);    /* the disc the outfits come from (NULL or empty: none) */
int rr_rr3d_available(void);
const char *rr_rr3d_signature(void);     /* 16 hex digits of the converted riders, "" without the disc (online: both PCs the same?) */
int rr_rr3d_index(int outfit);            /* 0-11 for a Road Rash 3D outfit, else -1 */
/* Costumes (outfit set RR_COSTUME_SET; owner_assets.c): outfit sheets of ours for the game's own bodies. */
#define RR_COSTUME_SET 97
int rr_costume_index(int outfit);         /* 0.. for a costume outfit, else -1 */
int rr_costume_look(int index,const unsigned char **tex,const uint16_t **pal);   /* 128x60 sheet (127 = see-through) and 128 colours */
int rr_costume_parts(int index,RrRr3dLook *out);   /* part map and colour use for the colour rows; model fields 0 */
int rr_rr3d_look(int look,RrRr3dLook *out);
/* The outfit's texture sheet in the chosen colours, fitted into w x h 0xAARRGGBB; 0 if unavailable. */
int rr_look_preview(int outfit,int colour,uint32_t *rgb,unsigned w,unsigned h);
/* 3D rider preview (rider_model.h): the rider on the bike, turned yaw degrees,
 * ss = supersampling 1-3. 0 when the disc's models could not be read. */
int rr_look_preview3d(int outfit,int colour,int paint,double yaw,uint32_t *rgb,unsigned w,unsigned h,int ss);
int rr_original_text(HDC,const wchar_t*,int,int,int,int,int,int,COLORREF);
/* One BS-v2 still the game holds in RAM (menu_titles.cpp); pixels 0xRRGGBB, free() them. */
int rr_mdec_decode(const unsigned char *data,size_t size,unsigned *w,unsigned *h,uint32_t **pixels);
/* The title banners of /DATA/FE/TITLES.STR in file order, decoded by rr_art_open. */
int rr_title_count(void);
/* The demo courses' beta loading cards (race ids 32-37, FSLOAD.TCM), decoded by rr_art_open; 384x240. */
const RrArt *rr_demo_card(int index);
const RrArt *rr_title_get(int index);
#ifdef __cplusplus
}
#endif
