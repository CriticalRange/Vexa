// Result file shared by the D3D11 and D3D9 tests, see compare.py for the layout.
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <vector>

static FILE *g_file;
static const char *g_filter;
static int g_count;

static bool want(const char *name) { return !g_filter || strstr(name, g_filter); }

static void record(const char *name, uint32_t w, uint32_t h, float tolerance, float share, const float *rgba) {
  struct { char name[48]; uint32_t w, h; float tolerance, share; } head = {};
  strncpy(head.name, name, 47); head.w = w; head.h = h; head.tolerance = tolerance; head.share = share;
  fwrite(&head, sizeof(head), 1, g_file); fwrite(rgba, 16, w * h, g_file); fflush(g_file); g_count++;
}

static uint32_t g_seed = 1;
static uint32_t rnd() { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }

static bool open_results(int argc, char **argv) {
  g_filter = argc > 2 ? argv[2] : nullptr;
  g_file = argc > 1 ? fopen(argv[1], "wb") : nullptr;
  if (!g_file) printf("usage: test <result file> [name filter]\n");
  return g_file;
}
