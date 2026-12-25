#pragma once
#include <stdio.h>
static int failures;
#define CHECK(c) do { if (!(c)) { printf("%s line %d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
