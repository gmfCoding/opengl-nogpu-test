/*
 * Headless OpenGL cube renderer using OSMesa (Mesa software rasterizer).
 * No GPU or display server required.
 *
 * Build:
 *   make
 * Run:
 *   ./cube
 * Output:
 *   cube.png  (800x600 PNG)
 */

#include <GL/osmesa.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH  800
#define HEIGHT 600

/* --------------------------------------------------------------------------
 * PNG save — buf is RGBA (4 bytes/pixel, bottom-up from OSMesa)
 * Converts to RGB and flips rows so PNG is top-down.
 * -------------------------------------------------------------------------- */
static int save_png(const char *path, unsigned char *buf, int w, int h)
{
    /* Build a flipped, packed-RGB scratch buffer */
    unsigned char *rgb = (unsigned char *)malloc((size_t)w * (size_t)h * 3);
    if (!rgb) return -1;

    for (int y = 0; y < h; y++) {
        /* OSMesa bottom-up → PNG top-down */
        unsigned char *src = buf  + (size_t)(h - 1 - y) * (size_t)w * 4;
        unsigned char *dst = rgb  + (size_t)y            * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            dst[x*3 + 0] = src[x*4 + 0]; /* R */
            dst[x*3 + 1] = src[x*4 + 1]; /* G */
            dst[x*3 + 2] = src[x*4 + 2]; /* B */
        }
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) { perror(path); free(rgb); return -1; }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING,
                                              NULL, NULL, NULL);
    if (!png) { fclose(fp); free(rgb); return -1; }

    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_write_struct(&png, NULL); fclose(fp); free(rgb); return -1; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        fclose(fp); free(rgb);
        return -1;
    }

    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h,
                 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT,
                 PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    for (int y = 0; y < h; y++)
        png_write_row(png, rgb + (size_t)y * (size_t)w * 3);

    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    free(rgb);
    return 0;
}

/* --------------------------------------------------------------------------
 * Cube geometry (fixed-function, one colour per face)
 * -------------------------------------------------------------------------- */
static void draw_cube(void)
{
    glBegin(GL_QUADS);

    /* Front  – red */
    glColor3f(0.90f, 0.20f, 0.20f);
    glNormal3f( 0,  0,  1);
    glVertex3f(-1, -1,  1);  glVertex3f( 1, -1,  1);
    glVertex3f( 1,  1,  1);  glVertex3f(-1,  1,  1);

    /* Back   – green */
    glColor3f(0.20f, 0.85f, 0.20f);
    glNormal3f( 0,  0, -1);
    glVertex3f( 1, -1, -1);  glVertex3f(-1, -1, -1);
    glVertex3f(-1,  1, -1);  glVertex3f( 1,  1, -1);

    /* Left   – blue */
    glColor3f(0.20f, 0.20f, 0.90f);
    glNormal3f(-1,  0,  0);
    glVertex3f(-1, -1, -1);  glVertex3f(-1, -1,  1);
    glVertex3f(-1,  1,  1);  glVertex3f(-1,  1, -1);

    /* Right  – yellow */
    glColor3f(0.95f, 0.95f, 0.10f);
    glNormal3f( 1,  0,  0);
    glVertex3f( 1, -1,  1);  glVertex3f( 1, -1, -1);
    glVertex3f( 1,  1, -1);  glVertex3f( 1,  1,  1);

    /* Top    – cyan */
    glColor3f(0.10f, 0.90f, 0.90f);
    glNormal3f( 0,  1,  0);
    glVertex3f(-1,  1,  1);  glVertex3f( 1,  1,  1);
    glVertex3f( 1,  1, -1);  glVertex3f(-1,  1, -1);

    /* Bottom – magenta */
    glColor3f(0.90f, 0.20f, 0.90f);
    glNormal3f( 0, -1,  0);
    glVertex3f(-1, -1, -1);  glVertex3f( 1, -1, -1);
    glVertex3f( 1, -1,  1);  glVertex3f(-1, -1,  1);

    glEnd();
}

/* --------------------------------------------------------------------------
 * Main
 * -------------------------------------------------------------------------- */
int main(void)
{
    /* 1. Create an OSMesa RGBA context with a 24-bit depth buffer.
     *    4-byte-aligned RGBA avoids the stripe artifacts seen with 3-byte RGB. */
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    if (!ctx) {
        fprintf(stderr, "OSMesaCreateContextExt failed\n");
        return 1;
    }

    /* 2. Allocate the CPU-side framebuffer (R G B A, 4 bytes/pixel) */
    unsigned char *fb = (unsigned char *)malloc((size_t)WIDTH * HEIGHT * 4);
    if (!fb) {
        fprintf(stderr, "malloc failed\n");
        OSMesaDestroyContext(ctx);
        return 1;
    }

    /* 3. Make context current, bound to our buffer */
    if (!OSMesaMakeCurrent(ctx, fb, GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) {
        fprintf(stderr, "OSMesaMakeCurrent failed\n");
        free(fb);
        OSMesaDestroyContext(ctx);
        return 1;
    }

    /* 4. OpenGL state -------------------------------------------------------- */
    glViewport(0, 0, WIDTH, HEIGHT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);   /* suppress Mesa software-renderer dither stripes */
    glShadeModel(GL_SMOOTH);

    /* Basic directional light */
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);

    GLfloat lpos[]     = { 4.0f, 5.0f, 4.0f, 1.0f };
    GLfloat lambient[] = { 0.25f, 0.25f, 0.25f, 1.0f };
    GLfloat ldiffuse[] = { 1.0f,  1.0f,  1.0f,  1.0f };
    GLfloat lspec[]    = { 0.5f,  0.5f,  0.5f,  1.0f };
    glLightfv(GL_LIGHT0, GL_POSITION, lpos);
    glLightfv(GL_LIGHT0, GL_AMBIENT,  lambient);
    glLightfv(GL_LIGHT0, GL_DIFFUSE,  ldiffuse);
    glLightfv(GL_LIGHT0, GL_SPECULAR, lspec);

    /* 5. Projection ---------------------------------------------------------- */
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(45.0, (double)WIDTH / (double)HEIGHT, 0.1, 100.0);

    /* 6. Camera -------------------------------------------------------------- */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    gluLookAt(3.5, 2.5, 3.5,   /* eye    */
              0.0, 0.0, 0.0,   /* target */
              0.0, 1.0, 0.0);  /* up     */

    /* 7. Draw ---------------------------------------------------------------- */
    glClearColor(0.12f, 0.12f, 0.18f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    draw_cube();

    glFinish();

    /* 8. Save to PNG --------------------------------------------------------- */
    const char *out = "cube.png";
    if (save_png(out, fb, WIDTH, HEIGHT) == 0)
        printf("Saved %s  (%dx%d)\n", out, WIDTH, HEIGHT);
    else
        fprintf(stderr, "Failed to save %s\n", out);

    free(fb);
    OSMesaDestroyContext(ctx);
    return 0;
}
