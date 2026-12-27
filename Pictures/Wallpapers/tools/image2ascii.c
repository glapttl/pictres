#include <ft2build.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include FT_FREETYPE_H

#define OUT_W 2560
#define BG 0.4       /* 0 = black, 1 = original */
#define FONT_SIZE 12 /* smaller = more detail */
#define CH (FONT_SIZE + 1)
#define CHARS " .:-=+*#%@"
#define LOG(...) (fprintf(stderr, "[ascii] " __VA_ARGS__), fputc('\n', stderr))

static void die(const char *msg) {
  fprintf(stderr, "%s\n", msg);
  exit(1);
}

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
    die("usage: image2ascii input output.png");
  }

  char src[2048], out[2048], cmd[8192];
  quote(src, sizeof src, argv[1]);
  quote(out, sizeof out, argv[2]);
  LOG("reading %s", argv[1]);

  /* decode and resize; PPM output tells us the size */
  snprintf(cmd, sizeof cmd,
           "ffmpeg -v error -i %s -vf scale=%d:-1:flags=lanczos -frames:v 1 "
           "-pix_fmt rgb24 -f image2pipe -c:v ppm -",
           src, OUT_W);
  FILE *in = popen(cmd, "r");
  int w, h, maxv;

  if (!in || fscanf(in, "P6 %d %d %d", &w, &h, &maxv) != 3) {
    die("cannot read image");
  }

  fgetc(in);
  size_t size = (size_t)w * h * 3;
  unsigned char *img = malloc(size);

  if (!img || fread(img, 1, size, in) != size) {
    die("short read");
  }

  pclose(in);
  LOG("image: %dx%d", w, h);

  char path[4096] = "";
  FILE *fc = popen("fc-match -f '%{file}' monospace:bold", "r");

  if (!fc || !fgets(path, sizeof path, fc)) {
    die("fc-match failed");
  }

  pclose(fc);
  LOG("font: %s", path);

  FT_Library lib;
  FT_Face face;

  if (FT_Init_FreeType(&lib) || FT_New_Face(lib, path, 0, &face)) {
    die("cannot load font");
  }

  FT_Set_Pixel_Sizes(face, 0, FONT_SIZE);

  if (FT_Load_Char(face, 'M', FT_LOAD_DEFAULT)) {
    die("glyph failed");
  }

  int cw = (face->glyph->advance.x + 32) >> 6;
  int cols = (w + cw - 1) / cw, rows = (h + CH - 1) / CH;
  LOG("grid: %dx%d, cell %dx%d", cols, rows, cw, CH);
  int ascender = face->size->metrics.ascender >> 6;

  /* average color of each cell */
  unsigned char *avg = malloc((size_t)cols * rows * 3);

  if (!avg) {
    die("out of memory");
  }

  for (int cy = 0; cy < rows; cy++) {
    for (int cx = 0; cx < cols; cx++) {
      long sum[3] = {0}, n = 0;

      for (int y = cy * CH; y < (cy + 1) * CH && y < h; y++) {
        for (int x = cx * cw; x < (cx + 1) * cw && x < w; x++, n++) {
          for (int c = 0; c < 3; c++) {
            sum[c] += img[((size_t)y * w + x) * 3 + c];
          }
        }
      }

      for (int c = 0; c < 3; c++) {
        avg[(cy * cols + cx) * 3 + c] = sum[c] / n;
      }
    }
  }

  /* dim the picture */
  for (size_t i = 0; i < size; i++) {
    img[i] *= BG;
  }

  /* draw characters */
  for (int i = 0; i < cols * rows; i++) {
    if (i % cols == 0)
      fprintf(stderr, "\r[ascii] drawing %d%%", (i / cols + 1) * 100 / rows);

    int r = avg[i * 3], g = avg[i * 3 + 1], b = avg[i * 3 + 2];
    double lum = (r * 299 + g * 587 + b * 114) / 255000.0;
    char ch = CHARS[(int)(pow(lum, 0.6) * (strlen(CHARS) - 1))];

    if (FT_Load_Char(face, ch, FT_LOAD_RENDER)) {
      die("glyph failed");
    }

    int max = r > g ? r : g;

    if (b > max) {
      max = b;
    }

    if (max < 1) {
      max = 1;
    }

    double boost = fmin(1.6, 255.0 / max);
    int color[3] = {r * boost, g * boost, b * boost};

    FT_GlyphSlot s = face->glyph;
    int x0 = (i % cols) * cw + s->bitmap_left;
    int y0 = (i / cols) * CH + ascender - s->bitmap_top;

    for (int gy = 0; gy < (int)s->bitmap.rows; gy++) {
      for (int gx = 0; gx < (int)s->bitmap.width; gx++) {
        int x = x0 + gx, y = y0 + gy;

        if (x < 0 || x >= w || y < 0 || y >= h) {
          continue;
        }

        int a = s->bitmap.buffer[gy * s->bitmap.pitch + gx];
        unsigned char *p = img + ((size_t)y * w + x) * 3;

        for (int c = 0; c < 3; c++) {
          p[c] += (color[c] - p[c]) * a / 255;
        }
      }
    }
  }

  snprintf(cmd, sizeof cmd,
           "ffmpeg -v error -y -f rawvideo -pix_fmt rgb24 -s %dx%d -i - "
           "-frames:v 1 -update 1 %s",
           w, h, out);
  FILE *wr = popen(cmd, "w");

  if (!wr || fwrite(img, 1, size, wr) != size) {
    die("write failed");
  }

  LOG("\n[ascii] saving %s", argv[2]);

  if (pclose(wr)) {
    LOG("ffmpeg failed");

    return 1;
  }

  LOG("done");

  return 0;
}
