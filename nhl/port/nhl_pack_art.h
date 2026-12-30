/* [NHL-375] Team-pack art made by the game itself from plain pictures (PNG / JPG / BMP), nhl_pack_art.cpp.
 * Shared by the three ports: nothing here knows a game's paths or ids. */
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct PaImg {
    int w = 0, h = 0;
    std::vector<uint8_t> px;   /* RGBA, top row first */
    bool ok() const { return w > 0 && h > 0; }
};

bool  pa_load(const std::filesystem::path& path, PaImg& im);           /* any picture Windows can decode */
PaImg pa_load_crest(const std::filesystem::path& path);                /* + white border made transparent, trimmed */
PaImg pa_placeholder(const std::string& text, uint32_t rgb); /* a disc in the colour with the text on it */

/* The pictures the menus want, as canvases of W x H */
PaImg pa_crest(const PaImg& logo, int W, int H, double frac, bool colours15 = false);
uint32_t pa_main_colour(const PaImg& im);                    /* 0xRRGGBB */
PaImg pa_backdrop(const PaImg& logo, int W, int H);          /* large, fading out to a circle (team select) */
PaImg pa_pill(const PaImg& logo, int W, int H, uint32_t rgb);/* small logo: a glossy bar in the team's colour, the logo cropped by it */
PaImg pa_calendar(const PaImg& logo, int W, int H);          /* season calendar day */
PaImg pa_reflection(const PaImg& logo, int W, int H);        /* the logo and its reflection */
PaImg pa_portrait(const PaImg& face, int W, int H);          /* head picture: centred, standing on the bottom of the visible part */
PaImg pa_cover(const PaImg& im, int W, int H);               /* fill the canvas, cropping what does not fit */
PaImg pa_stretch(const PaImg& im, int W, int H);
PaImg pa_strip(const PaImg& im, int W, int H);               /* centre line: a wide picture is turned to the upright strip */
PaImg pa_center_ice(const PaImg& logo, int W, int H);        /* centre-ice logo with the slit the red line shows through */

/* An Apt picture file (BIGF with one RefPack DDS: logos, portraits, jersey previews) */
bool pa_big_size(const std::vector<uint8_t>& tmpl, int& w, int& h);
bool pa_big_read(const std::vector<uint8_t>& tmpl, PaImg& im);          /* A8R8G8B8 files only */
bool pa_big_make(const std::vector<uint8_t>& tmpl, const PaImg& im, std::vector<uint8_t>& out);

/* A rendering file (RenderWare 4, chunkzip or plain) with one texture; its name's digits `from` become `to`
 * (same length). The output is plain (the game reads both). */
bool pa_rw4_size(const std::vector<uint8_t>& tmpl, int& w, int& h);
bool pa_rw4_make(const std::vector<uint8_t>& tmpl, const PaImg& im, const std::string& from, const std::string& to, std::vector<uint8_t>& out);
/* [NHL-377] for the editor's previews: any single-texture file of the game (an Apt picture file or a rendering file) */
bool pa_any_read(const std::vector<uint8_t>& f, PaImg& im);
PaImg pa_shrink(const PaImg& im, int most);                             /* no side longer than `most` */
PaImg pa_lying(const PaImg& im);                                       /* a centre line, left to right */
/* The whole ice as one picture (1024 x 2048, one end at the top), put on the centre ice logo's own piece of ice, stretched
 * over the rink: the texture, and the rink's file with that piece stretched (intl = the wide rink) */
PaImg pa_full_ice(const PaImg& im, int W = 1024);                       /* W x 2W; 1024, 2048 or 4096 */
/* [NHL-378] the sharp copy the PC's renderer uses in its place: DXT3 with its smaller copies; and a texture file's own pixels */
void pa_dxt3_chain(const PaImg& im, std::vector<uint8_t>& out);
bool pa_rw4_pixels(const std::vector<uint8_t>& f, std::vector<uint8_t>& px, int& w, int& h);   /* the largest copy */
bool pa_rw4_tall(std::vector<uint8_t>& f);                               /* 1024 x 1024 texture file -> 1024 x 2048 */
bool pa_ice_mesh(const std::vector<uint8_t>& f, bool intl, std::vector<uint8_t>& out);
bool pa_save_png(const std::filesystem::path& path, const PaImg& im);
bool pa_unchunk(const std::vector<uint8_t>& f, std::vector<uint8_t>& raw);   /* chunkzip -> plain (a plain file is copied) */

/* Plain jersey preview for the jersey select screen: `stock` = the same mannequin in different jerseys, so
 * the pixels that differ are the jersey. */
PaImg pa_jersey_preview(const std::vector<PaImg>& stock, uint32_t rgb);
/* [NHL-384] A texture file with several textures (a jersey's), unpacked by pa_unchunk first: put a picture on the one named
 * <pre>..<suf> (larger than it was when the picture is, up to `most`), make the relief and shine maps of <pre> even, and
 * give the names another id (not a longer one) */
bool pa_rw4_put(std::vector<uint8_t>& d, const std::string& pre, const std::string& suf, const PaImg& im, int most);
int  pa_rw4_flat(std::vector<uint8_t>& d, const std::string& pre);
int  pa_rw4_rename(std::vector<uint8_t>& d, const std::string& to);
