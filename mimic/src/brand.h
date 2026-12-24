/* brand.h — machine window logos and icons. Linked only into full mimicVM. */

#ifndef MIMIC_BRAND_H
#define MIMIC_BRAND_H

#include <stddef.h>

typedef enum {
    BRAND_NONE = 0,
    BRAND_EXOR,
    BRAND_COCO,
    BRAND_COCO1,
    BRAND_COCO2,
    BRAND_COCO3,
    BRAND_DRAGON,
    BRAND_APF
} brand_id;

brand_id brand_from_title(const char *title);
const char *brand_wm_class(brand_id id);
const char *brand_wm_name(brand_id id);

/* Fill out with an existing branding file path. Returns 0 on success. */
int brand_logo_path(brand_id id, char *out, size_t n);
int brand_icon_path(brand_id id, char *out, size_t n);
int brand_icon_rgba_path(brand_id id, char *out, size_t n);

#endif
