/* Probe Wine through Windows APIs in a disposable prefix. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <mshtml.h>
#include <stdio.h>

static int glyph(const WCHAR *face, WCHAR ch, int code)
{
    HDC dc = CreateCompatibleDC(NULL);
    HFONT font = CreateFontW(24, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, face);
    HGDIOBJ old = SelectObject(dc, font);
    WORD index = 0xffff;
    WCHAR actual[128];
    int ok = GetTextFaceW(dc, 128, actual) && !lstrcmpiW(face, actual) &&
        GetGlyphIndicesW(dc, &ch, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) == 1 && index != 0xffff && index;
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteDC(dc);
    return ok ? 0 : code;
}

static int html(void)
{
    IHTMLDocument2 *doc;
    IHTMLElement *element = NULL;
    IPersistStreamInit *init;
    BSTR tag;
    if (FAILED(OleInitialize(NULL))) return 20;
    if (FAILED(CoCreateInstance(&CLSID_HTMLDocument, NULL, CLSCTX_INPROC_SERVER,
            &IID_IHTMLDocument2, (void **)&doc))) return 21;
    if (FAILED(IHTMLDocument2_QueryInterface(doc, &IID_IPersistStreamInit, (void **)&init))) return 22;
    if (FAILED(IPersistStreamInit_InitNew(init))) return 23;
    tag = SysAllocString(L"div");
    if (FAILED(IHTMLDocument2_createElement(doc, tag, &element)) || !element) return 24;
    if (!GetModuleHandleW(L"xul.dll")) return 25;
    SysFreeString(tag);
    IHTMLElement_Release(element);
    IPersistStreamInit_Release(init);
    IHTMLDocument2_Release(doc);
    OleUninitialize();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    if (!strcmp(argv[1], "gecko")) return html();
    if (!strcmp(argv[1], "vcrun2010")) {
        HMODULE dll = LoadLibraryW(L"msvcr100.dll");
        return dll && GetProcAddress(dll, "_wtoi") ? 0 : 30;
    }
    if (!strcmp(argv[1], "fonts")) {
        int rc;
        if ((rc = glyph(L"Source Han Sans SC", 0x6c49, 10))) return rc;
        if ((rc = glyph(L"Microsoft YaHei", 0x5b57, 11))) return rc;
        if ((rc = glyph(L"MS Gothic", 0x3042, 12))) return rc;
        if ((rc = glyph(L"Malgun Gothic", 0xd55c, 13))) return rc;
        if ((rc = glyph(L"Arial Unicode MS", 0x4e2d, 14))) return rc;
        return glyph(L"Liberation Sans", L'A', 15);
    }
    return 2;
}
