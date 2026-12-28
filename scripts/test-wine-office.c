// Run inside a clean Wine4Office prefix, without Microsoft Office installed.
#define COBJMACROS
#include <windows.h>
#include <wincrypt.h>
#include <initguid.h>
#include <dwrite.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <roapi.h>
#include <winstring.h>
#include <stdio.h>

static int draw_letter(IDWriteFontCollection *collection, IDWriteBitmapRenderTarget *target,
                       IDWriteRenderingParams *params, const WCHAR *name, UINT32 codepoint)
{
    IDWriteFontFamily *family = NULL;
    IDWriteFont *font = NULL;
    IDWriteFontFace *face = NULL;
    UINT32 index;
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

static int check_winrt(void)
{
    const WCHAR *classes[] = {
        L"Windows.ApplicationModel.Core.CoreApplication",
        L"Windows.ApplicationModel.DataTransfer.DataTransferManager",
        L"Windows.System.Profile.RetailInfo",
        L"Windows.UI.ViewManagement.ApplicationView",
        L"Windows.Foundation.Collections.PropertySet",
        L"Windows.Security.Authentication.Web.Core.WebAuthenticationCoreManager",
        L"Windows.Security.Authentication.Web.Core.WebTokenRequest"
    };
    int result = 0;
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 50;
    for (unsigned int i = 0; i < ARRAYSIZE(classes); ++i) {
        HSTRING name = NULL;
        IActivationFactory *factory = NULL;
        if (FAILED(WindowsCreateString(classes[i], lstrlenW(classes[i]), &name)) ||
            FAILED(RoGetActivationFactory(name, &IID_IActivationFactory, (void **)&factory)) || !factory)
            result = 51 + i;
        if (factory) IUnknown_Release((IUnknown *)factory);
        WindowsDeleteString(name);
        if (result) break;
    }
    RoUninitialize();
    return result;
}

static int check_case_mapping(void)
{
    WCHAR text[8];
    if (LCMapStringEx(L"zh-CN", LCMAP_LOWERCASE, L"AbC", -1, text, ARRAYSIZE(text), NULL, NULL, 0) != 4 ||
        lstrcmpW(text, L"abc")) return 96;
    if (LCMapStringEx(L"invalid-locale", LCMAP_UPPERCASE, L"a", 1, text, 1, NULL, NULL, 0) ||
        GetLastError() != ERROR_INVALID_PARAMETER) return 97;
    if (LCMapStringEx(L"en-US", LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, L"a", 1,
                      text, 1, NULL, NULL, 0) != 1 || text[0] != 'A') return 98;
    if (!LCMapStringEx(L"en-US", LCMAP_SORTKEY, L"abc", -1, NULL, 0, NULL, NULL, 0)) return 99;
    return 0;
}

// Office delay-loads this USER32 export when opening its sign-in popup.
static int check_popup(void)
{
    typedef BOOL (WINAPI *position_fn)(const POINT *, const SIZE *, UINT, RECT *, RECT *);
    position_fn position = (position_fn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "CalculatePopupWindowPosition");
    POINT anchor = { 100, 100 };
    SIZE size = { 80, 40 };
    RECT popup, overlap, exclude = { 95, 95, 110, 110 };
    if (!position) return 92;
    if (!position(&anchor, &size, TPM_CENTERALIGN | TPM_BOTTOMALIGN, NULL, &popup) ||
        popup.left != 60 || popup.right != 140 || popup.top != 60 || popup.bottom != 100) return 93;
    if (!position(&anchor, &size, TPM_VERTICAL, &exclude, &popup) ||
        IntersectRect(&overlap, &popup, &exclude) || popup.left != exclude.right) return 94;
    anchor.x = GetSystemMetrics(SM_CXSCREEN) - 1;
    anchor.y = GetSystemMetrics(SM_CYSCREEN) - 1;
    if (!position(&anchor, &size, 0, NULL, &popup) || popup.right > anchor.x + 1 || popup.bottom > anchor.y + 1 ||
        popup.right - popup.left != size.cx || popup.bottom - popup.top != size.cy) return 95;
    return 0;
}

// Use the local certificate store only. No network or account is required.
static int check_system_roots(void)
{
    HCERTSTORE roots = CertOpenSystemStoreW(0, L"ROOT");
    if (!roots) return 90;
    PCCERT_CONTEXT cert = CertEnumCertificatesInStore(roots, NULL);
    int result = cert ? 0 : 91;
    if (cert) CertFreeCertificateContext(cert);
    CertCloseStore(roots, 0);
    return result;
}

// Office saves through a sibling temporary file, then replaces the original.
// This D: belongs to the disposable WineOfficeTest runtime.
static int check_save(void)
{
    const WCHAR original[] = L"D:\\original.docx", pending[] = L"D:\\pending.tmp";
    for (int step = 0; step < 3; ++step) {
        HANDLE file = CreateFileW(pending, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        DWORD written;
        if (file == INVALID_HANDLE_VALUE) return 80;
        BOOL ok = WriteFile(file, &step, sizeof(step), &written, NULL);
        CloseHandle(file);
        if (!ok || written != sizeof(step)) return 81;
        if (step == 1) {
            if (!ReplaceFileW(original, pending, NULL, 0, NULL, NULL)) return 82;
        } else if (!MoveFileExW(pending, original, step ? MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH : 0))
            return 83;
    }
    return 0;
}

int main(void)
{
    IDWriteFactory *factory = NULL;
    IDWriteFontCollection *collection = NULL;
    IDWriteGdiInterop *interop = NULL;
    IDWriteBitmapRenderTarget *target = NULL;
    IDWriteRenderingParams *params = NULL;
    int result = check_save();
    if (!result) result = check_case_mapping();
    if (!result) result = check_popup();
    if (!result) result = check_system_roots();
    if (!result) result = check_winrt();
    if (result) return result;
    result = 30;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&factory)) ||
        FAILED(IDWriteFactory_GetSystemFontCollection(factory, &collection, TRUE)) ||
        FAILED(IDWriteFactory_GetGdiInterop(factory, &interop)) ||
        FAILED(IDWriteGdiInterop_CreateBitmapRenderTarget(interop, NULL, 96, 96, &target)) ||
        FAILED(IDWriteFactory_CreateRenderingParams(factory, &params)))
        goto cleanup;
    result = draw_letter(collection, target, params, L"Times New Roman", 'A');
    if (result) { result += 10; goto cleanup; }
    result = draw_letter(collection, target, params, L"Arial", 'A');
    if (result) { result += 20; goto cleanup; }
    // Wine 11.14 requests the neutral JP family for zh-cn when Segoe UI
    // lacks a Han glyph. Exercise the family lookup and the drawn pixels.
    result = draw_letter(collection, target, params, L"Noto Sans CJK JP", 0x767b);
    if (result) { result += 60; goto cleanup; }
    result = draw_letter(collection, target, params, L"Noto Sans CJK SC", 0x5f55);
    if (result) { result += 70; goto cleanup; }
    result = check_effects();
    if (!result) puts("Office graphics and WinRT OK");
cleanup:
    if (params) IDWriteRenderingParams_Release(params);
    if (target) IDWriteBitmapRenderTarget_Release(target);
    if (interop) IDWriteGdiInterop_Release(interop);
    if (collection) IDWriteFontCollection_Release(collection);
    if (factory) IDWriteFactory_Release(factory);
    return result;
}
