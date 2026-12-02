// MKWMP_TYPEOF_UNQUAL(x): the type of x without const or volatile. C23's typeof_unqual where the compiler has it
// (clang 19, GCC 14); before that, the type of x read as a value: C11 6.3.2.1p2's lvalue conversion drops the
// qualifiers, and the comma operator makes x a value (the PS5 build is clang 18). Not for arrays (they decay).
#ifndef MKWMP_UNQUAL_H
#define MKWMP_UNQUAL_H

#if (defined(__clang__) && __clang_major__ >= 19) || (!defined(__clang__) && defined(__GNUC__) && __GNUC__ >= 14)
#define MKWMP_TYPEOF_UNQUAL(x) __typeof_unqual__(x)
#else
#define MKWMP_TYPEOF_UNQUAL(x) __typeof__(((void)0, (x)))
#endif

#endif
