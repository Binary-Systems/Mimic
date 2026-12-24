/* brand.c — find EXOR, CoCo, Dragon, and APF branding files. */

#include "brand.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

static const char *logo_name(brand_id id)
{
    switch (id) {
    case BRAND_EXOR: return "exor-logo.png";
    case BRAND_COCO: return "coco-logo.png";
    case BRAND_COCO1: return "coco1-logo.png";
    case BRAND_COCO2: return "coco2-logo.png";
    case BRAND_COCO3: return "coco3-logo.png";
    case BRAND_DRAGON: return "dragon-logo.png";
    case BRAND_APF: return "apf-logo.png";
    default: return NULL;
    }
}

static const char *icon_name(brand_id id)
{
    switch (id) {
    case BRAND_EXOR: return "exor-icon.png";
    case BRAND_COCO: return "coco-icon.png";
    case BRAND_COCO1: return "coco1-icon.png";
    case BRAND_COCO2: return "coco2-icon.png";
    case BRAND_COCO3: return "coco3-icon.png";
    case BRAND_DRAGON: return "dragon-icon.png";
    case BRAND_APF: return "apf-icon.png";
    default: return NULL;
    }
}

static const char *rgba_name(brand_id id)
{
    switch (id) {
    case BRAND_EXOR: return "exor-icon.rgba";
    case BRAND_COCO: return "coco-icon.rgba";
    case BRAND_COCO1: return "coco1-icon.rgba";
    case BRAND_COCO2: return "coco2-icon.rgba";
    case BRAND_COCO3: return "coco3-icon.rgba";
    case BRAND_DRAGON: return "dragon-icon.rgba";
    case BRAND_APF: return "apf-icon.rgba";
    default: return NULL;
    }
}

brand_id brand_from_title(const char *title)
{
    if (!title || !title[0]) return BRAND_NONE;
    if (strcmp(title, "EXOR") == 0 || strcmp(title, "EXORterm") == 0 ||
        strcmp(title, "EXORciser") == 0)
        return BRAND_EXOR;
    if (strcmp(title, "CoCo1") == 0 || strcmp(title, "Coco1") == 0)
        return BRAND_COCO1;
    if (strcmp(title, "CoCo2") == 0 || strcmp(title, "Coco2") == 0)
        return BRAND_COCO2;
    if (strcmp(title, "CoCo3") == 0 || strcmp(title, "Coco3") == 0)
        return BRAND_COCO3;
    if (strcmp(title, "CoCo") == 0 || strcmp(title, "Coco") == 0)
        return BRAND_COCO;
    if (strcmp(title, "Dragon") == 0) return BRAND_DRAGON;
    if (strcmp(title, "APF") == 0) return BRAND_APF;
    return BRAND_NONE;
}

const char *brand_wm_class(brand_id id)
{
    switch (id) {
    case BRAND_EXOR: return "EXOR";
    case BRAND_COCO:
    case BRAND_COCO1:
    case BRAND_COCO2:
    case BRAND_COCO3:
        return "CoCo";
    case BRAND_DRAGON: return "Dragon";
    case BRAND_APF: return "APF";
    default: return "mimicVM";
    }
}

const char *brand_wm_name(brand_id id)
{
    return brand_wm_class(id);
}

static int exists(const char *path)
{
    return path && path[0] && access(path, R_OK) == 0;
}

static int exe_dir(char *out, size_t n)
{
#ifdef __APPLE__
    char buf[1024];
    uint32_t len = sizeof buf;
    if (_NSGetExecutablePath(buf, &len) != 0) return -1;
    {
        char real[1024];
        if (!realpath(buf, real)) snprintf(real, sizeof real, "%s", buf);
        snprintf(buf, sizeof buf, "%s", real);
    }
#else
    char buf[1024];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (len < 0) return -1;
    buf[len] = 0;
#endif
    {
        char *slash = strrchr(buf, '/');
        if (!slash) return -1;
        *slash = 0;
        if (strlen(buf) + 1 > n) return -1;
        memcpy(out, buf, strlen(buf) + 1);
    }
    return 0;
}

static int try_dir(const char *dir, const char *file, char *out, size_t n)
{
    if (!dir || !dir[0] || !file) return -1;
    if (snprintf(out, n, "%s/%s", dir, file) >= (int)n) return -1;
    return exists(out) ? 0 : -1;
}

static int find_file(const char *file, char *out, size_t n)
{
    const char *env = getenv("MIMIC_BRAND");
    char dir[1024];
    if (env && try_dir(env, file, out, n) == 0) return 0;
    if (exe_dir(dir, sizeof dir) == 0) {
        if (try_dir(dir, file, out, n) == 0) return 0;
        {
            char parent[1100];
            snprintf(parent, sizeof parent, "%s/branding", dir);
            if (try_dir(parent, file, out, n) == 0) return 0;
            snprintf(parent, sizeof parent, "%s/../branding", dir);
            if (try_dir(parent, file, out, n) == 0) return 0;
            snprintf(parent, sizeof parent, "%s/../mimic/branding", dir);
            if (try_dir(parent, file, out, n) == 0) return 0;
            snprintf(parent, sizeof parent, "%s/../../mimic/branding", dir);
            if (try_dir(parent, file, out, n) == 0) return 0;
            snprintf(parent, sizeof parent, "%s/../share/mimic/branding", dir);
            if (try_dir(parent, file, out, n) == 0) return 0;
        }
    }
    if (try_dir("/usr/local/share/mimic/branding", file, out, n) == 0) return 0;
    {
        const char *home = getenv("HOME");
        char local[1100];
        if (home) {
            snprintf(local, sizeof local, "%s/.local/share/mimic/branding", home);
            if (try_dir(local, file, out, n) == 0) return 0;
        }
    }
    if (try_dir("mimic/branding", file, out, n) == 0) return 0;
    if (try_dir("branding", file, out, n) == 0) return 0;
    return -1;
}

int brand_logo_path(brand_id id, char *out, size_t n)
{
    return find_file(logo_name(id), out, n);
}

int brand_icon_path(brand_id id, char *out, size_t n)
{
    return find_file(icon_name(id), out, n);
}

int brand_icon_rgba_path(brand_id id, char *out, size_t n)
{
    return find_file(rgba_name(id), out, n);
}
