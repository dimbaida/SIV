#pragma once

// For numbers that a file can set to anything: printf() writes NaN and
// infinity differently on each system.
struct number {
    char str[32];
};

struct number number(double v, int digits);

#define NUM(v, digits) number(v, digits).str
