#pragma once

#include <cstddef>

void hostResetFlash();
void hostWriteFlash(size_t offset, const void *data, size_t size);
