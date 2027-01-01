/* The menu with Dear ImGui. It runs in memps and not in the game, and is drawn by the processor into memory of
 * its own: an error here can't end the game, and nothing has to be known of the graphics chip. overlay.c brings
 * the picture over. */
#include "menu.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

extern "C" const unsigned char menu_font[], menu_font_end[];

/* ---------- drawing by hand ---------- */

typedef struct { uint32_t *to; int w, h; const unsigned char *font; int fw, fh; } sheet_t;

static inline void blend(uint32_t *p, ImU32 c, unsigned a) { /* a: 0 to 255 */
    if (!a) return;
    uint32_t d = *p;
    a += a >> 7;
    uint32_t rb = (d & 0xff00ff) + ((((c & 0xff00ff) - (d & 0xff00ff)) * a) >> 8), g = (d & 0xff00) + ((((c & 0xff00) - (d & 0xff00)) * a) >> 8);
    *p = (rb & 0xff00ff) | (g & 0xff00) | 0xff000000;
}
static inline unsigned font_at(const sheet_t *s, float u, float v) {
    int x = (int)(u * (float)s->fw), y = (int)(v * (float)s->fh);
    return x < 0 || y < 0 || x >= s->fw || y >= s->fh ? 0 : s->font[y * s->fw + x];
}

/* Two triangles that are an upright rectangle: letters, backgrounds and most lines. */
static bool box(const sheet_t *s, const ImDrawVert *a, const ImDrawVert *b, const ImDrawVert *c, const ImDrawVert *d, const int clip[4]) {
    if (a->col != b->col || a->col != c->col || a->col != d->col || a->pos.y != b->pos.y || b->pos.x != c->pos.x || c->pos.y != d->pos.y || d->pos.x != a->pos.x) return false;
    float x0 = a->pos.x, y0 = a->pos.y, x1 = c->pos.x, y1 = c->pos.y;
    if (x1 <= x0 || y1 <= y0) return false;
    int l = (int)ceilf(x0 - .5f), t = (int)ceilf(y0 - .5f), r = (int)ceilf(x1 - .5f), m = (int)ceilf(y1 - .5f);
    float du = (c->uv.x - a->uv.x) / (x1 - x0), dv = (c->uv.y - a->uv.y) / (y1 - y0);
    bool plain = a->uv.x == c->uv.x && a->uv.y == c->uv.y;
    unsigned alpha = a->col >> 24;
    if (l < clip[0]) l = clip[0];
    if (t < clip[1]) t = clip[1];
    if (r > clip[2]) r = clip[2];
    if (m > clip[3]) m = clip[3];
    if (plain) alpha = alpha * font_at(s, a->uv.x, a->uv.y) / 255;
    for (int y = t; y < m; y++) {
        uint32_t *p = s->to + y * s->w;
        float v = a->uv.y + ((float)y + .5f - y0) * dv;
        for (int x = l; x < r; x++) blend(p + x, a->col, plain ? alpha : alpha * font_at(s, a->uv.x + ((float)x + .5f - x0) * du, v) / 255);
    }
    return true;
}

static float side(const ImVec2 &a, const ImVec2 &b, float x, float y) { return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x); }
static void triangle(const sheet_t *s, const ImDrawVert *a, const ImDrawVert *b, const ImDrawVert *c, const int clip[4]) {
    float area = side(a->pos, b->pos, c->pos.x, c->pos.y);
    if (area == 0) return;
    if (area < 0) { const ImDrawVert *t = b; b = c; c = t; area = -area; }
    int l = (int)floorf(ImMin(a->pos.x, ImMin(b->pos.x, c->pos.x))), r = (int)ceilf(ImMax(a->pos.x, ImMax(b->pos.x, c->pos.x)));
    int t = (int)floorf(ImMin(a->pos.y, ImMin(b->pos.y, c->pos.y))), m = (int)ceilf(ImMax(a->pos.y, ImMax(b->pos.y, c->pos.y)));
    l = ImMax(l, clip[0]); t = ImMax(t, clip[1]); r = ImMin(r, clip[2]); m = ImMin(m, clip[3]);
    /* On an edge that two triangles share, the point belongs to one of them only. */
    auto edge = [](const ImVec2 &p, const ImVec2 &q) { return (p.y == q.y && q.x > p.x) || q.y < p.y; };
    bool e0 = edge(b->pos, c->pos), e1 = edge(c->pos, a->pos), e2 = edge(a->pos, b->pos);
    for (int y = t; y < m; y++) for (int x = l; x < r; x++) {
        float px = (float)x + .5f, py = (float)y + .5f, w0 = side(b->pos, c->pos, px, py), w1 = side(c->pos, a->pos, px, py), w2 = side(a->pos, b->pos, px, py);
        if (w0 < 0 || w1 < 0 || w2 < 0 || (w0 == 0 && !e0) || (w1 == 0 && !e1) || (w2 == 0 && !e2)) continue;
        w0 /= area; w1 /= area; w2 /= area;
        auto mix = [&](int k) { return w0 * (float)(a->col >> k & 255) + w1 * (float)(b->col >> k & 255) + w2 * (float)(c->col >> k & 255) + .5f; };
        ImU32 col = a->col == b->col && a->col == c->col ? a->col : IM_COL32((int)mix(0), (int)mix(8), (int)mix(16), (int)mix(24));
        unsigned f = font_at(s, w0 * a->uv.x + w1 * b->uv.x + w2 * c->uv.x, w0 * a->uv.y + w1 * b->uv.y + w2 * c->uv.y);
        blend(s->to + y * s->w + x, col, (col >> 24) * f / 255);
    }
}

static void paint(sheet_t *s, ImDrawData *d) {
    /* The letters are in our own memory already, so a picture of them is ready as soon as it is asked for. */
    if (d->Textures) for (ImTextureData *t : *d->Textures) {
        if (t->Status == ImTextureStatus_WantDestroy) { t->SetTexID(ImTextureID_Invalid); t->SetStatus(ImTextureStatus_Destroyed); }
        else if (t->Status != ImTextureStatus_OK && t->Status != ImTextureStatus_Destroyed) { t->SetTexID((ImTextureID)1); t->SetStatus(ImTextureStatus_OK); }
    }
    for (int i = 0; i < d->CmdListsCount; i++) {
        const ImDrawList *l = d->CmdLists[i];
        for (const ImDrawCmd &c : l->CmdBuffer) {
            if (c.UserCallback) continue;
            int clip[4] = { ImMax(0, (int)c.ClipRect.x), ImMax(0, (int)c.ClipRect.y), ImMin(s->w, (int)c.ClipRect.z), ImMin(s->h, (int)c.ClipRect.w) };
            if (clip[0] >= clip[2] || clip[1] >= clip[3]) continue;
            const ImTextureData *f = c.TexRef._TexData;
            if (!f || f->BytesPerPixel != 1) continue;
            s->font = f->Pixels;
            s->fw = f->Width;
            s->fh = f->Height;
            const ImDrawIdx *q = l->IdxBuffer.Data + c.IdxOffset;
            const ImDrawVert *v = l->VtxBuffer.Data + c.VtxOffset;
            for (unsigned k = 0; k + 2 < c.ElemCount; k += 3) {
                if (k + 5 < c.ElemCount && q[k + 3] == q[k] && q[k + 4] == q[k + 2] && box(s, v + q[k], v + q[k + 1], v + q[k + 2], v + q[k + 5], clip)) { k += 3; continue; }
                triangle(s, v + q[k], v + q[k + 1], v + q[k + 2], clip);
            }
        }
    }
}

/* ---------- the menu ---------- */

static ImFont *body, *small;
static int made_for, page = -1;
static bool opened;

static void start(int w) { /* for this width, and again when it is another one */
    if (made_for) ImGui::DestroyContext();
    made_for = w;
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.LogFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
    io.Fonts->TexDesiredFormat = ImTextureFormat_Alpha8; /* before the first letter */
    float k = (float)w / 1024;
    ImFontConfig f;
    f.FontDataOwnedByAtlas = false;
    f.PixelSnapH = true;
    f.OversampleH = f.OversampleV = 1;
    int size = (int)(menu_font_end - menu_font);
    void *data = (void *)(uintptr_t)menu_font;
    body = io.Fonts->AddFontFromMemoryTTF(data, size, floorf(46 * k), &f);
    small = io.Fonts->AddFontFromMemoryTTF(data, size, floorf(34 * k), &f);
    ImGuiStyle &s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.ScaleAllSizes(k * 2.6f);
    s.WindowRounding = s.WindowBorderSize = s.ChildRounding = 0;
    s.FrameRounding = floorf(8 * k);
    s.WindowPadding = ImVec2(floorf(30 * k), floorf(22 * k));
    s.ScrollbarSize = floorf(14 * k);
    s.Colors[ImGuiCol_WindowBg] = ImVec4(.06f, .07f, .09f, 1);
    s.Colors[ImGuiCol_Header] = s.Colors[ImGuiCol_HeaderHovered] = s.Colors[ImGuiCol_HeaderActive] = ImVec4(0, 0, 0, 0); /* row() draws it */
    s.Colors[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0); /* the row itself shows where one is */
    s.Colors[ImGuiCol_Separator] = ImVec4(.17f, .2f, .26f, 1);
}

void menu_fresh(void) { opened = true; }
static char brand[20] = "memps";
void menu_brand(const char *name) { snprintf(brand, sizeof brand, "%s", name); }

static const ImU32 DIM = IM_COL32(140, 150, 168, 255), GOLD = IM_COL32(255, 174, 51, 255), LINE = IM_COL32(74, 86, 108, 255), HERE = IM_COL32(43, 54, 71, 255);

/* A line with a name, a word about it, and a switch. */
static bool row(const menu_item_t *x, float width, float k) {
    ImGui::PushID(x->page * 100000 + x->id);
    ImVec2 at = ImGui::GetCursorScreenPos();
    float high = floorf((x->note[0] ? 104 : 72) * k), sw = floorf(74 * k), sh = floorf(38 * k), pad = floorf(14 * k);
    bool hit = ImGui::Selectable("##row", false, 0, ImVec2(width, high));
    bool here = ImGui::IsItemFocused();
    ImDrawList *d = ImGui::GetWindowDrawList();
    if (here) d->AddRectFilled(at, ImVec2(at.x + width, at.y + high), HERE, ImGui::GetStyle().FrameRounding);
    ImVec4 room(at.x + pad, at.y, at.x + width - sw - 2 * pad, at.y + high);
    float line = body->LegacySize;
    d->AddText(body, line, ImVec2(at.x + pad, at.y + floorf((x->note[0] ? 8 : 12) * k)), x->able || x->on ? IM_COL32(236, 240, 246, 255) : DIM, x->name, NULL, 0, &room);
    if (x->note[0]) d->AddText(small, small->LegacySize, ImVec2(at.x + pad, at.y + floorf(58 * k)), DIM, x->note, NULL, 0, &room);
    float sx = at.x + width - sw - pad, sy = at.y + floorf((high - sh) / 2);
    if (x->button) {
        d->AddRect(ImVec2(sx, sy), ImVec2(sx + sw, sy + sh), x->able ? GOLD : LINE, sh / 2, 0, ImMax(1.f, 3 * k));
    } else {
        d->AddRectFilled(ImVec2(sx, sy), ImVec2(sx + sw, sy + sh), x->on ? GOLD : LINE, sh / 2);
        float r = sh / 2 - floorf(5 * k);
        d->AddCircleFilled(ImVec2(x->on ? sx + sw - sh / 2 : sx + sh / 2, sy + sh / 2), r, x->able || x->on ? IM_COL32(250, 250, 250, 255) : DIM);
    }
    ImGui::PopID();
    return hit && (x->able || x->on);
}

int menu_draw(uint32_t *out, int w, int h, uint32_t buttons, float secs, const char *title, const char *said, const menu_item_t *item, int n) {
    static const char *const names[] = { "Changes", "Values", "Cheats", "Places", "Trainer" };
    static uint32_t was;
    if (made_for != w) start(w);
    float k = (float)w / 1024;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.DeltaTime = secs > 0 ? secs : 1.f / 60;
    if (opened) was = buttons; /* what opened it counts for nothing in it */
    uint32_t hit = buttons & ~was;
    was = buttons;
    static const struct { uint32_t bit; ImGuiKey key; } keys[] = { { 0x10, ImGuiKey_GamepadDpadUp }, { 0x40, ImGuiKey_GamepadDpadDown }, { 0x4000, ImGuiKey_GamepadFaceDown } };
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) io.AddKeyEvent(keys[i].key, (buttons & keys[i].bit) != 0);
    int count[MENU_PAGES] = { 0 }, done = -1, turn = (hit & 0x800 ? 1 : 0) - (hit & 0x400 ? 1 : 0);
    for (int i = 0; i < n; i++) count[item[i].page]++;
    bool first = opened;
    if (page < 0 || !count[page]) { first = true; for (page = 0; page < MENU_PAGES - 1 && !count[page]; page++) {} }
    if (turn) { first = true; do page = (page + turn + MENU_PAGES) % MENU_PAGES; while (!count[page] && n); }
    if (hit & 0x2000) done = -2;

    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("memps", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PushFont(body, 0);
    ImGui::TextColored(ImColor(GOLD), "%s", brand);
    ImGui::SameLine();
    ImGui::PopFont();
    ImGui::PushFont(small, 0);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + floorf(9 * k));
    ImGui::TextColored(ImColor(DIM), "%s", title);
    for (int i = 0; i < MENU_PAGES; i++) {
        if (!count[i]) continue;
        ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::TextColored(ImColor(i == page ? IM_COL32(255, 255, 255, 255) : DIM), i == MENU_TRAINER ? "%s" : "%s  %d", names[i], count[i]);
        if (i == page) ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + floorf(40 * k)), ImVec2(ImGui::GetItemRectMax().x, at.y + floorf(45 * k)), GOLD);
        ImGui::SameLine(0, floorf(44 * k));
    }
    ImGui::NewLine();
    ImGui::Dummy(ImVec2(1, floorf(6 * k)));
    ImGui::PopFont();
    ImGui::PushFont(body, 0);
    if (first) ImGui::SetNextWindowFocus();
    char id[16];
    snprintf(id, sizeof id, "list%d", page);
    ImGui::BeginChild(id, ImVec2(0, -floorf(58 * k)), ImGuiChildFlags_NavFlattened * 0);
    float width = ImGui::GetContentRegionAvail().x;
    bool top = true;
    for (int i = 0; i < n; i++) {
        if (item[i].page != page) continue;
        if (row(&item[i], width, k)) done = i;
        if (hit & 0x8000 && item[i].drop && ImGui::IsItemFocused()) done = MENU_DROP | i;
        if (top && first) { ImGui::SetItemDefaultFocus(); ImGui::SetScrollHereY(0); ImGui::SetKeyboardFocusHere(-1); }
        top = false;
    }
    if (!n) { ImGui::PushTextWrapPos(0); ImGui::TextColored(ImColor(DIM), "Nothing here yet. Save changes or values on the page, or open a cheat file there."); ImGui::PopTextWrapPos(); }
    ImGui::EndChild();
    ImGui::PopFont();
    ImGui::PushFont(small, 0);
    ImGui::Separator();
    if (said && *said) ImGui::TextColored(ImColor(GOLD), "%s", said); else ImGui::TextColored(ImColor(DIM), page == MENU_PLACE ? "Cross: go    Square: delete    Circle: close    L1 R1: page" : "Cross: switch    Circle: close    L1 R1: page");
    ImGui::PopFont();
    ImGui::End();
    ImGui::SetNavCursorVisible(true); /* without it the first Cross would only make it visible */
    ImGui::Render();
    opened = false;

    for (int i = 0; i < w * h; i++) out[i] = 0xff000000;
    sheet_t s = { out, w, h, NULL, 0, 0 };
    paint(&s, ImGui::GetDrawData());
    return done;
}
