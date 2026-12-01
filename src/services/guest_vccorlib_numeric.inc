/* C++/CX 的值型別採 WinRT 欄位順序，運算直接使用客體暫存器與呼叫端的結果空間。 */
#include <stdarg.h>

static HSTRING cx_string_copy(const WCHAR *text, UINT32 length) {
    HSTRING result = NULL;
    cx_check(WindowsCreateString(text, length, &result));
    return result;
}

HSTRING cx_string_Boolean(const unsigned char *value) {
    return *value ? cx_string_copy(L"true", 4) : cx_string_copy(L"false", 5);
}

HSTRING cx_string_char16(const uint16_t *value) {
    WCHAR unit = *value;
    return cx_string_copy(&unit, unit != 0);
}

static HSTRING cx_decimal(uint64_t value, int negative) {
    WCHAR text[21], *end = text + ARRAYSIZE(text), *start = end;
    do {
        *--start = (WCHAR)(L'0' + value % 10);
        value /= 10;
    } while (value);
    if (negative) *--start = L'-';
    return cx_string_copy(start, (UINT32)(end - start));
}

#define CX_DECIMAL(width) \
    HSTRING cx_string_uint##width(const uint##width##_t *value) { return cx_decimal(*value, 0); } \
    HSTRING cx_string_int##width(const int##width##_t *value) { \
        uint64_t bits = (uint64_t)*value; \
        return cx_decimal(*value < 0 ? 0 - bits : bits, *value < 0); \
    }
CX_DECIMAL(8)
CX_DECIMAL(16)
CX_DECIMAL(32)
CX_DECIMAL(64)
#undef CX_DECIMAL

int __cdecl __stdio_common_vswprintf_s(unsigned long long, WCHAR *, size_t, const WCHAR *, _locale_t, va_list);

static HSTRING cx_formatted_string(const WCHAR *format, ...) {
    WCHAR text[32];
    va_list args;
    va_start(args, format);
    int length = __stdio_common_vswprintf_s(0, text, ARRAYSIZE(text), format, NULL, args);
    va_end(args);
    if (length < 0) cx_raise(E_INVALIDARG);
    return cx_string_copy(text, (UINT32)length);
}

HSTRING cx_string_float32(const float *value) { return cx_formatted_string(L"%G", (double)*value); }
HSTRING cx_string_float64(const double *value) { return cx_formatted_string(L"%G", *value); }

HSTRING cx_string_Guid(const GUID *id) {
    WCHAR text[39];
    if (!StringFromGUID2(id, text, ARRAYSIZE(text))) cx_raise(E_FAIL);
    for (unsigned i = 0; i < ARRAYSIZE(text) - 1; ++i)
        if (text[i] >= L'A' && text[i] <= L'F') text[i] += L'a' - L'A';
    return cx_string_copy(text, ARRAYSIZE(text) - 1);
}

uintptr_t *cx_pointer_from_int(uintptr_t *out, int32_t value) {
    *out = (uintptr_t)(intptr_t)value;
    return out;
}

uintptr_t *cx_pointer_from_ptr(uintptr_t *out, void *value) {
    *out = (uintptr_t)value;
    return out;
}

int32_t cx_pointer_to_int(const uintptr_t *value) { return (int32_t)*value; }
void *cx_pointer_value(uintptr_t value) { return (void *)value; }

typedef struct { double value; int32_t unit; } CxGridLength;
typedef struct { double count; int64_t duration; int32_t type; } CxRepeat;
typedef struct { double row[4][4]; } CxMatrix;
_Static_assert(sizeof(CxGridLength) == 16 && offsetof(CxGridLength, unit) == 8, "GridLength ABI");
_Static_assert(sizeof(CxRepeat) == 24 && offsetof(CxRepeat, type) == 16, "RepeatBehavior ABI");
_Static_assert(sizeof(CxMatrix) == 128, "Matrix3D ABI");

CxGridLength *cx_grid_length(CxGridLength *out, double value, int32_t unit) {
    if (!__builtin_isfinite(value) || value < 0.0 || (uint32_t)unit > 2) cx_raise(E_INVALIDARG);
    out->value = unit == 0 ? 1.0 : value;
    out->unit = unit;
    return out;
}

CxRepeat *cx_repeat_count(CxRepeat *out, double count) {
    if (!__builtin_isfinite(count) || count <= 0.0) cx_raise(E_INVALIDARG);
    out->duration = 0;
    out->count = count;
    out->type = 0;
    return out;
}

#pragma GCC push_options
#pragma GCC target("sse2,fpmath=sse")

typedef double CxPair __attribute__((vector_size(16)));
static CxPair cx_scale_pair(const double *src, double scalar) {
    CxPair pair;
    __builtin_memcpy(&pair, src, sizeof(pair));
    return pair * (CxPair){scalar, scalar};
}

CxMatrix *cx_matrix_multiply(CxMatrix *out, CxMatrix left, CxMatrix right) {
    for (unsigned row = 0; row < 4; ++row) {
        for (unsigned col = 0; col < 4; col += 2) {
            CxPair pair = cx_scale_pair(right.row[0] + col, left.row[row][0]);
            for (unsigned k = 1; k < 4; ++k)
                pair += cx_scale_pair(right.row[k] + col, left.row[row][k]);
            __builtin_memcpy(out->row[row] + col, &pair, sizeof(pair));
        }
    }
    return out;
}

static int cx_affine(const CxMatrix *m) {
    return m->row[0][3] == 0.0 && m->row[1][3] == 0.0 && m->row[2][3] == 0.0 && m->row[3][3] == 1.0;
}

/* 按刪去的行與列取代數餘子式。仿射變換只取線性部分，平移不影響奇異性。 */
static double cx_cofactor(const CxMatrix *m, unsigned n, unsigned row, unsigned col) {
    static const unsigned char remaining[4][3] = {{1,2,3}, {0,2,3}, {0,1,3}, {0,1,2}};
    const unsigned char *r = remaining[row], *c = remaining[col];
    const double *a = m->row[r[0]], *b = m->row[r[1]];
    double det = a[c[0]] * b[c[1]] - b[c[0]] * a[c[1]];
    if (n == 4) {
        const double *d = m->row[r[2]];
        det = d[c[0]] * (a[c[1]] * b[c[2]] - b[c[1]] * a[c[2]])
            - b[c[0]] * (a[c[1]] * d[c[2]] - d[c[1]] * a[c[2]])
            + a[c[0]] * (b[c[1]] * d[c[2]] - d[c[1]] * b[c[2]]);
    }
    return (row + col) & 1U ? -det : det;
}

static double cx_determinant(const CxMatrix *m, unsigned n) {
    unsigned row = n - 1;
    double det = m->row[row][0] * cx_cofactor(m, n, row, 0);
    while (row) {
        --row;
        det += m->row[row][0] * cx_cofactor(m, n, row, 0);
    }
    return det;
}

static int cx_singular(double determinant) {
    return __builtin_fabs(determinant) < 10.0 * 1.1102230246251567e-16;
}

unsigned char cx_matrix_has_inverse(const CxMatrix *m) {
    return !cx_singular(cx_determinant(m, cx_affine(m) ? 3 : 4));
}

void cx_matrix_invert(CxMatrix *m) {
    unsigned n = cx_affine(m) ? 3 : 4;
    double det = cx_determinant(m, n);
    if (cx_singular(det)) cx_raise(E_INVALIDARG);
    double scale = 1.0 / det;
    CxMatrix inverse = *m;
    for (unsigned row = 0; row < n; ++row)
        for (unsigned col = 0; col < n; ++col)
            inverse.row[col][row] = cx_cofactor(m, n, row, col) * scale;
    if (n == 3) {
        for (unsigned col = 0; col < 3; ++col)
            inverse.row[3][col] = -(m->row[3][0] * inverse.row[0][col] +
                                    m->row[3][1] * inverse.row[1][col] +
                                    m->row[3][2] * inverse.row[2][col]);
    }
    *m = inverse;
}

#pragma GCC pop_options
