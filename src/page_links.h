#pragma once

#include <glib.h>

#include "document_version.h"

/* The links on each page */
typedef struct PageLinks PageLinks;

PageLinks *page_links_new(DocumentVersion *version);
void page_links_free(PageLinks *links);

/*
 * The links on `page`, top to bottom then left to right, with ties in
 * Poppler's order. Read under the document lock the first time.
 */
const PageLink *page_links_get(PageLinks *links, int page, guint *n_links);
