#include <ft2build.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include FT_FREETYPE_H

#define W 1280
#define H 720
#define FPS 10
#define FONT_SIZE 10
#define CH 11
#define CHARS " .:-=+*#%@"
#define NCHARS 10
#define LOG(...) (fprintf(stderr, "[ascii] " __VA_ARGS__), fputc('\n', stderr))

typedef struct {
  int w, h, left, top;
  unsigned char *a;
} Glyph;

static unsigned char frame[W * H * 3];

static void die(const char *msg) {
  fprintf(stderr, "%s\n", msg);
  exit(1);
}

/* wrap a filename in single quotes for the shell */
static void quote(char *d, size_t n, const char *s) {
  size_t i = 0;
  d[i++] = '\'';
  for (; *s && i + 6 < n; s++) {
    if (*s == '\'') {
      memcpy(d + i, "'\\''", 4);
      i += 4;
    } else
      d[i++] = *s;
  }

  if (*s) {
    die("filename too long");
  }

  d[i++] = '\'';
  d[i] = '\0';
}

int main(int argc, char **argv) {
  if (argc != 3) {
    die("usage: video2ascii input output.gif");
  }

  char path[4096] = "";
  FILE *fc = popen("fc-match -f '%{file}' monospace:bold", "r");

  if (!fc || !fgets(path, sizeof path, fc)) {
    die("fc-match failed");
  }

  pclose(fc);

  FT_Library lib;
  FT_Face face;

  if (FT_Init_FreeType(&lib) || FT_New_Face(lib, path, 0, &face)) {
    die("cannot load font");
  }

  FT_Set_Pixel_Sizes(face, 0, FONT_SIZE);

  /* render each character once */
  Glyph glyphs[NCHARS];
  for (int i = 0; i < NCHARS; i++) {
    if (FT_Load_Char(face, CHARS[i], FT_LOAD_RENDER)) {
      die("glyph failed");
    }

    FT_GlyphSlot s = face->glyph;
    Glyph *g = &glyphs[i];
    g->w = s->bitmap.width;
    g->h = s->bitmap.rows;
    g->left = s->bitmap_left;
    g->top = (face->size->metrics.ascender >> 6) - s->bitmap_top;
    g->a = malloc(g->w * g->h + 1);

    for (int y = 0; y < g->h; y++) {
      memcpy(g->a + y * g->w, s->bitmap.buffer + y * s->bitmap.pitch, g->w);
    }
  }

  if (FT_Load_Char(face, 'M', FT_LOAD_DEFAULT)) {
    die("glyph failed");
  }

  int cw = (face->glyph->advance.x + 32) >> 6;
  int cols = W / cw, rows = H / CH;

  char src[2048], out[2048], cmd[8192];
  quote(src, sizeof src, argv[1]);
  quote(out, sizeof out, argv[2]);

  snprintf(cmd, sizeof cmd,
           "ffmpeg -v error -i %s -vf "
           "'fps=%d,scale=%d:%d:force_original_aspect_ratio=increase,"
           "crop=%d:%d,scale=%d:%d' -f rawvideo -pix_fmt rgb24 -",
           src, FPS, W, H, W, H, cols, rows);
  FILE *reader = popen(cmd, "r");

  snprintf(cmd, sizeof cmd,
           "ffmpeg -v error -y -f rawvideo -pix_fmt rgb24 -s %dx%d -r %d -i - "
           "-filter_complex 'split[a][b];[a]palettegen=stats_mode=single[p];"
           "[b][p]paletteuse=new=1:dither=none' -loop 0 %s",
           W, H, FPS, out);
  FILE *writer = popen(cmd, "w");
  if (!reader || !writer) {
    die("cannot start ffmpeg");
  }

  size_t size = (size_t)cols * rows * 3;
  unsigned char *data = malloc(size);

  LOG("converting %s: %dx%d grid, %d fps", argv[1], cols, rows, FPS);

  int frames = 0;

  while (fread(data, 1, size, reader) == size) {
    memset(frame, 0, sizeof frame);

    for (int i = 0; i < cols * rows; i++) {
      int r = data[i * 3], g = data[i * 3 + 1], b = data[i * 3 + 2];
      int x = (i % cols) * cw, y = (i / cols) * CH;

      /* dim background */
      for (int py = y; py < y + CH; py++) {
        for (int px = x; px < x + cw; px++) {
          unsigned char *p = frame + (py * W + px) * 3;
          p[0] = r * 2 / 5;
          p[1] = g * 2 / 5;
          p[2] = b * 2 / 5;
        }
      }

      double lum = (r * 299 + g * 587 + b * 114) / 255000.0;
      Glyph *gl = &glyphs[(int)(pow(lum, 0.6) * (NCHARS - 1))];

      int max = r > g ? r : g;

      if (b > max) {
        max = b;
      }

      if (max < 1) {
        max = 1;
      }

      double boost = fmin(1.6, 255.0 / max);
      int color[3] = {r * boost, g * boost, b * boost};

      /* brighter character on top */
      for (int gy = 0; gy < gl->h; gy++) {
        for (int gx = 0; gx < gl->w; gx++) {
          int px = x + gl->left + gx, py = y + gl->top + gy;
          if (px < 0 || px >= W || py < 0 || py >= H)
            continue;
          int a = gl->a[gy * gl->w + gx];
          unsigned char *p = frame + (py * W + px) * 3;
          for (int c = 0; c < 3; c++)
            p[c] += (color[c] - p[c]) * a / 255;
        }
      }
    }

    if (fwrite(frame, 1, sizeof frame, writer) != sizeof frame) {
      die("write failed");
    }

    frames++;
    fprintf(stderr, "\r[ascii] frame %d (%.1fs)", frames, (double)frames / FPS);
  }

  pclose(reader);
  LOG("\n[ascii] encoding GIF...");

  if (pclose(writer)) {
    LOG("ffmpeg failed");

    return 1;
  }

  if (frames == 0) {
    LOG("no frames read, check the input");

    return 1;
  }

  LOG("done: %d frames -> %s", frames, argv[2]);

  return 0;
}
