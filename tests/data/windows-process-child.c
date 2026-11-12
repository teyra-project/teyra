#include <wchar.h>

int wmain(int argc, wchar_t **argv) {
    static const wchar_t unicode[] = {0x0416, 0xd83d, 0xde00, 0};
    const wchar_t *expected[] = {
        L"", L"plain", L"two words", L"x\"y", L"trailing\\", L"a\\\"b",
        unicode, L"$;&|", L"tab\there", L"  ", L"\\\\x"
    };
    int count = (int)(sizeof(expected) / sizeof(expected[0]));
    if (argc != count + 1) return 90;
    for (int i = 0; i < count; i++) {
        if (wcscmp(argv[i + 1], expected[i]) != 0) return 20 + i;
    }
    return 7;
}
