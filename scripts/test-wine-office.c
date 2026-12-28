// Run inside a clean Wine4Office prefix, without Microsoft Office installed.
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <dwrite.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <stdio.h>

static int draw_letter(IDWriteFontCollection *collection, IDWriteBitmapRenderTarget *target,
                       IDWriteRenderingParams *params, const WCHAR *name)
{
    IDWriteFontFamily *family = NULL;
    IDWriteFont *font = NULL;
    IDWriteFontFace *face = NULL;
    UINT32 index, codepoint = 'A';
    BOOL present;
    UINT16 glyph = 0;
    FLOAT advance = 36;
    DWRITE_GLYPH_OFFSET offset = {0};
    HDC dc = IDWriteBitmapRenderTarget_GetMemoryDC(target);
    int result = 1;

    if (FAILED(IDWriteFontCollection_FindFamilyName(collection, name, &index, &present)) || !present)
        return result;
    result = 2;
    if (FAILED(IDWriteFontCollection_GetFontFamily(collection, index, &family)) ||
        FAILED(IDWriteFontFamily_GetFirstMatchingFont(family, DWRITE_FONT_WEIGHT_NORMAL,
               DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font)) ||
        FAILED(IDWriteFont_CreateFontFace(font, &face)) ||
        FAILED(IDWriteFontFace_GetGlyphIndices(face, &codepoint, 1, &glyph)) || !glyph)
        goto cleanup;

    DWRITE_GLYPH_RUN run = {face, 36, 1, &glyph, &advance, &offset, FALSE, 0};
    result = 3;
    if (!PatBlt(dc, 0, 0, 96, 96, WHITENESS) ||
        FAILED(IDWriteBitmapRenderTarget_DrawGlyphRun(target, 8, 56, DWRITE_MEASURING_MODE_NATURAL,
               &run, params, RGB(0, 0, 0), NULL)))
        goto cleanup;
    // A successful HRESULT alone does not guarantee visible glyphs.
    int ink = 0;
    for (int y = 0; y < 96; ++y)
        for (int x = 0; x < 96; ++x)
            if (GetPixel(dc, x, y) < 0x808080) ++ink;
    result = ink > 12 ? 0 : 4;
cleanup:
    if (face) IDWriteFontFace_Release(face);
    if (font) IDWriteFont_Release(font);
    if (family) IDWriteFontFamily_Release(family);
    return result;
}

// Check the runtime selected by Wine's loader, not just the prefix copy.
static int check_effects(void)
{
    const CLSID *required[] = {&CLSID_D2D13DTransform, &CLSID_D2D1Atlas, &CLSID_D2D1Tile};
    ID2D1Factory1 *factory = NULL;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1,
                                NULL, (void **)&factory))) return 40;
    for (unsigned int i = 0; i < ARRAYSIZE(required); ++i) {
        ID2D1Properties *properties = NULL;
        if (FAILED(ID2D1Factory1_GetEffectProperties(factory, required[i], &properties))) {
            ID2D1Factory1_Release(factory);
            return 41 + i;
        }
        IUnknown_Release((IUnknown *)properties);
    }
    ID2D1Factory1_Release(factory);
    return 0;
}

int main(void)
{
    IDWriteFactory *factory = NULL;
    IDWriteFontCollection *collection = NULL;
    IDWriteGdiInterop *interop = NULL;
    IDWriteBitmapRenderTarget *target = NULL;
    IDWriteRenderingParams *params = NULL;
    int result = 30;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory)) ||
        FAILED(IDWriteFactory_GetSystemFontCollection(factory, &collection, TRUE)) ||
        FAILED(IDWriteFactory_GetGdiInterop(factory, &interop)) ||
        FAILED(IDWriteGdiInterop_CreateBitmapRenderTarget(interop, NULL, 96, 96, &target)) ||
        FAILED(IDWriteFactory_CreateRenderingParams(factory, &params)))
        goto cleanup;
    result = draw_letter(collection, target, params, L"Times New Roman");
    if (result) { result += 10; goto cleanup; }
    result = draw_letter(collection, target, params, L"Arial");
    if (result) { result += 20; goto cleanup; }
    result = check_effects();
    if (!result) puts("Office graphics OK");
cleanup:
    if (params) IDWriteRenderingParams_Release(params);
    if (target) IDWriteBitmapRenderTarget_Release(target);
    if (interop) IDWriteGdiInterop_Release(interop);
    if (collection) IDWriteFontCollection_Release(collection);
    if (factory) IDWriteFactory_Release(factory);
    return result;
}
