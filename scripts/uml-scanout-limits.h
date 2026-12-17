#ifndef UML_SCANOUT_LIMITS_H
#define UML_SCANOUT_LIMITS_H

/* Keep the bounds and cache policy in sync with uml-present.rs. */
#define UML_SCANOUT_MAX_EDGE 4096u
#define UML_SCANOUT_LEGACY_PIXELS (8u << 20)
#define UML_SCANOUT_WAYLAND_PIXELS (10u << 20)
#define UML_SCANOUT_BASE_CACHE_PIXELS (16u << 20)

static inline int uml_scanout_dimensions(unsigned width, unsigned height, int wayland) {
    return width && height && width <= UML_SCANOUT_MAX_EDGE && height <= UML_SCANOUT_MAX_EDGE &&
           width * height <= (wayland ? UML_SCANOUT_WAYLAND_PIXELS : UML_SCANOUT_LEGACY_PIXELS);
}

static inline unsigned uml_scanout_cache_pixels(unsigned frame_pixels) {
    const unsigned triple = frame_pixels <= UML_SCANOUT_WAYLAND_PIXELS ?
        3 * frame_pixels : 3 * UML_SCANOUT_WAYLAND_PIXELS;
    return triple > UML_SCANOUT_BASE_CACHE_PIXELS ? triple : UML_SCANOUT_BASE_CACHE_PIXELS;
}
#endif
