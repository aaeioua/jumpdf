#pragma once

#include <cairo.h>
#include <glib.h>
#include <stdbool.h>

/* Document at a specific version */
typedef struct DocumentVersion DocumentVersion;

/* x1 < x2 and y1 < y2 */
typedef struct {
    double x1;
    double y1;
    double x2;
    double y2;
} PageRect;

/* Where a destination leads */
typedef struct {
    /* -1 when it leads nowhere */
    int page;
    bool has_top;
    /* From the page's top */
    double top;
} PageTarget;

typedef enum {
    PAGE_LINK_GOTO,
    PAGE_LINK_URI,
    PAGE_LINK_OTHER,
} PageLinkKind;

typedef struct {
    PageRect area;
    PageLinkKind kind;
    /* PAGE_LINK_GOTO only */
    PageTarget target;
    /* PAGE_LINK_URI only */
    char *uri;
} PageLink;

/* One item of the Outline (flattened) */
typedef struct {
    char *title;
    /* 0 for top-level items, 1 for their children, etc. */
    int depth;
    PageTarget target;
} OutlineEntry;

DocumentVersion *document_version_new(GBytes *bytes, GError **error);
void document_version_free(DocumentVersion *version);

int document_version_n_pages(const DocumentVersion *version);
/* Unscaled */
void document_version_page_size(const DocumentVersion *version, int page,
    double *width, double *height);

cairo_surface_t *document_version_render(DocumentVersion *version, int page,
    double scale);

/* Of PageRect */
GArray *document_version_find(DocumentVersion *version, int page,
    const char *query, bool case_sensitive, guint *n_matches);

/* Of PageLink */
GArray *document_version_links(DocumentVersion *version, int page);

/* Of OutlineEntry */
GArray *document_version_outline(DocumentVersion *version);

void document_version_hold(DocumentVersion *version);
void document_version_release(DocumentVersion *version);

struct _PopplerDest;
PageTarget document_version_resolve_dest(DocumentVersion *version,
    const struct _PopplerDest *dest);
