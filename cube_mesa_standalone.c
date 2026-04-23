/*
 * cube.c — headless spinning-cube renderer.
 *
 * Uses OSMesa (Mesa CPU software renderer) to draw an OpenGL cube into an
 * offscreen RGBA framebuffer, encodes each frame to JPEG with libjpeg-turbo,
 * and pushes it to a built-in HTTP server that streams MJPEG to any browser.
 *
 * Build:   make
 * Run:     ./cube
 * Watch:   open http://localhost:8080/ in a browser
 */

#define _POSIX_C_SOURCE 199309L

#include <math.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <time.h>

#include <GL/osmesa.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <jpeglib.h>

#include "server.h"

/* -------------------------------------------------------------------------
 * Configuration
 * ---------------------------------------------------------------------- */
#define WIDTH        800
#define HEIGHT       600
#define FPS          30
#define DEG_PER_SEC  45.0

/* -------------------------------------------------------------------------
 * Cube geometry
 * ---------------------------------------------------------------------- */
static void draw_cube(void)
{
    glBegin(GL_QUADS);

    /* Front  — red */
    glColor3f(0.90f, 0.20f, 0.20f);  glNormal3f( 0,  0,  1);
    glVertex3f(-1,-1, 1); glVertex3f( 1,-1, 1);
    glVertex3f( 1, 1, 1); glVertex3f(-1, 1, 1);

    /* Back   — green */
    glColor3f(0.20f, 0.85f, 0.20f);  glNormal3f( 0,  0, -1);
    glVertex3f( 1,-1,-1); glVertex3f(-1,-1,-1);
    glVertex3f(-1, 1,-1); glVertex3f( 1, 1,-1);

    /* Left   — blue */
    glColor3f(0.20f, 0.20f, 0.90f);  glNormal3f(-1,  0,  0);
    glVertex3f(-1,-1,-1); glVertex3f(-1,-1, 1);
    glVertex3f(-1, 1, 1); glVertex3f(-1, 1,-1);

    /* Right  — yellow */
    glColor3f(0.95f, 0.95f, 0.10f);  glNormal3f( 1,  0,  0);
    glVertex3f( 1,-1, 1); glVertex3f( 1,-1,-1);
    glVertex3f( 1, 1,-1); glVertex3f( 1, 1, 1);

    /* Top    — cyan */
    glColor3f(0.10f, 0.90f, 0.90f);  glNormal3f( 0,  1,  0);
    glVertex3f(-1, 1, 1); glVertex3f( 1, 1, 1);
    glVertex3f( 1, 1,-1); glVertex3f(-1, 1,-1);

    /* Bottom — magenta */
    glColor3f(0.90f, 0.20f, 0.90f);  glNormal3f( 0, -1,  0);
    glVertex3f(-1,-1,-1); glVertex3f( 1,-1,-1);
    glVertex3f( 1,-1, 1); glVertex3f(-1,-1, 1);

    glEnd();
}

/* -------------------------------------------------------------------------
 * JPEG encode
 *
 * Input:  OSMesa RGBA framebuffer (bottom-up, 4 bytes/pixel).
 * Output: *out → heap-allocated JPEG (caller must free).
 *         return → byte length, 0 on failure.
 * ---------------------------------------------------------------------- */
static size_t encode_jpeg(const unsigned char *rgba, unsigned char **out)
{
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr       jerr;
    unsigned long               outlen = 0;
    *out = NULL;

    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, out, &outlen);

    cinfo.image_width      = (JDIMENSION)WIDTH;
    cinfo.image_height     = (JDIMENSION)HEIGHT;
    cinfo.input_components = 3;
    cinfo.in_color_space   = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, 85, TRUE);
    jpeg_start_compress(&cinfo, TRUE);

    unsigned char *row = (unsigned char *)malloc((size_t)WIDTH * 3);
    if (!row) { jpeg_destroy_compress(&cinfo); return 0; }

    while (cinfo.next_scanline < (JDIMENSION)HEIGHT) {
        int                  y   = HEIGHT - 1 - (int)cinfo.next_scanline;
        const unsigned char *s   = rgba + (size_t)y * WIDTH * 4;
        for (int x = 0; x < WIDTH; x++) {
            row[x*3+0] = s[x*4+0];
            row[x*3+1] = s[x*4+1];
            row[x*3+2] = s[x*4+2];
        }
        JSAMPROW ptr = (JSAMPROW)row;
        jpeg_write_scanlines(&cinfo, &ptr, 1);
    }
    free(row);

    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    return (size_t)outlen;
}

/* -------------------------------------------------------------------------
 * Wall-clock time in seconds (monotonic)
 * ---------------------------------------------------------------------- */
static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* -------------------------------------------------------------------------
 * Main
 * ---------------------------------------------------------------------- */
int main(void)
{
    /* OSMesa context — RGBA, 24-bit depth */
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    if (!ctx) { fputs("OSMesaCreateContextExt failed\n", stderr); return 1; }

    unsigned char *fb = (unsigned char *)malloc((size_t)WIDTH * HEIGHT * 4);
    if (!fb) { OSMesaDestroyContext(ctx); return 1; }

    if (!OSMesaMakeCurrent(ctx, fb, GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) {
        fputs("OSMesaMakeCurrent failed\n", stderr);
        free(fb); OSMesaDestroyContext(ctx); return 1;
    }

    /* One-time GL state */
    glViewport(0, 0, WIDTH, HEIGHT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);
    glShadeModel(GL_SMOOTH);

    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_COLOR_MATERIAL);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);

    GLfloat lambient[]  = { 0.25f, 0.25f, 0.25f, 1.0f };
    GLfloat ldiffuse[]  = { 1.00f, 1.00f, 1.00f, 1.0f };
    GLfloat lspecular[] = { 0.50f, 0.50f, 0.50f, 1.0f };
    glLightfv(GL_LIGHT0, GL_AMBIENT,  lambient);
    glLightfv(GL_LIGHT0, GL_DIFFUSE,  ldiffuse);
    glLightfv(GL_LIGHT0, GL_SPECULAR, lspecular);

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    gluPerspective(45.0, (double)WIDTH / (double)HEIGHT, 0.1, 100.0);

    glClearColor(0.07f, 0.07f, 0.12f, 1.0f);

    /* Start HTTP server */
    if (server_start(8080) < 0) { free(fb); OSMesaDestroyContext(ctx); return 1; }
    printf("Serving at  http://localhost:8080/\n");
    printf("Stream at   http://localhost:8080/stream\n");
    printf("Press Ctrl-C to stop.\n");
    fflush(stdout);

    /* Render loop */
    const long frame_ns = 1000000000L / FPS;

    for (;;) {
        double t_start = now_sec();
        float  angle   = (float)fmod(t_start * DEG_PER_SEC, 360.0);

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity();
        gluLookAt(3.5, 2.5, 3.5,  0.0, 0.0, 0.0,  0.0, 1.0, 0.0);

        /* Fix light in world space (set after camera, before cube rotation) */
        GLfloat lpos[] = { 4.0f, 5.0f, 4.0f, 1.0f };
        glLightfv(GL_LIGHT0, GL_POSITION, lpos);

        glRotatef(angle, 0.4f, 1.0f, 0.3f);
        draw_cube();
        glFinish();

        unsigned char *jpeg     = NULL;
        size_t         jpeg_len = encode_jpeg(fb, &jpeg);
        if (jpeg && jpeg_len > 0)
            server_push_frame(jpeg, jpeg_len);
        free(jpeg);

        long sleep_ns = frame_ns - (long)((now_sec() - t_start) * 1e9);
        if (sleep_ns > 0) {
            struct timespec sl = { 0, sleep_ns };
            nanosleep(&sl, NULL);
        }
    }

    free(fb);
    OSMesaDestroyContext(ctx);
    return 0;
}
