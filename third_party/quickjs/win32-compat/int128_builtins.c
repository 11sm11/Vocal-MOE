/* 128-bit division helpers for QuickJS built with clang-cl on Windows.
   clang lowers unsigned __int128 division to compiler-rt's __udivti3, which the MSVC
   linker does not provide. These implement it (and the related helpers) with shifts,
   so no 128-bit division is emitted here. */
typedef unsigned __int128 bmoe_u128;
typedef __int128 bmoe_i128;

static bmoe_u128 bmoe_udivmod128(bmoe_u128 n, bmoe_u128 d, bmoe_u128 *rem)
{
    bmoe_u128 q = 0, r = 0;
    int i;
    if (d == 0) {
        if (rem) *rem = 0;
        return 0;
    }
    for (i = 127; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) {
            r -= d;
            q |= (bmoe_u128)1 << i;
        }
    }
    if (rem) *rem = r;
    return q;
}

bmoe_u128 __udivti3(bmoe_u128 a, bmoe_u128 b)
{
    return bmoe_udivmod128(a, b, 0);
}

bmoe_u128 __umodti3(bmoe_u128 a, bmoe_u128 b)
{
    bmoe_u128 r;
    bmoe_udivmod128(a, b, &r);
    return r;
}

bmoe_i128 __divti3(bmoe_i128 a, bmoe_i128 b)
{
    int neg = (a < 0) != (b < 0);
    bmoe_u128 ua = a < 0 ? (bmoe_u128)0 - (bmoe_u128)a : (bmoe_u128)a;
    bmoe_u128 ub = b < 0 ? (bmoe_u128)0 - (bmoe_u128)b : (bmoe_u128)b;
    bmoe_u128 q = bmoe_udivmod128(ua, ub, 0);
    return neg ? (bmoe_i128)((bmoe_u128)0 - q) : (bmoe_i128)q;
}

bmoe_i128 __modti3(bmoe_i128 a, bmoe_i128 b)
{
    bmoe_u128 ua = a < 0 ? (bmoe_u128)0 - (bmoe_u128)a : (bmoe_u128)a;
    bmoe_u128 ub = b < 0 ? (bmoe_u128)0 - (bmoe_u128)b : (bmoe_u128)b;
    bmoe_u128 r;
    bmoe_udivmod128(ua, ub, &r);
    return a < 0 ? (bmoe_i128)((bmoe_u128)0 - r) : (bmoe_i128)r;
}
