#include <math.h>
#include <stdio.h>

#include "number.h"

struct number number(double v, int digits)
{
    struct number n;
    if (isnan(v))
        snprintf(n.str, sizeof(n.str), "nan");
    else if (isinf(v))
        snprintf(n.str, sizeof(n.str), v < 0 ? "-inf" : "inf");
    else
        snprintf(n.str, sizeof(n.str), "%.*g", digits, v);
    return n;
}
