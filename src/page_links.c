#include "page_links.h"

struct PageLinks {
    DocumentVersion *version;
    int n_pages;
    /* PageLink per page, NULL until the page is read */
    GArray **pages;
};

static GArray *read_page(DocumentVersion *version, int page);
static gint compare_reading_order(gconstpointer left, gconstpointer right);

PageLinks *page_links_new(DocumentVersion *version)
{
    PageLinks *links = g_new0(PageLinks, 1);
    links->version = version;
    links->n_pages = document_version_n_pages(version);
    links->pages = g_new0(GArray *, links->n_pages);

    return links;
}

void page_links_free(PageLinks *links)
{
    if (links == NULL) {
        return;
    }

    for (int page = 0; page < links->n_pages; page++) {
        g_clear_pointer(&links->pages[page], g_array_unref);
    }

    g_free(links->pages);
    g_free(links);
}

const PageLink *page_links_get(PageLinks *links, int page, guint *n_links)
{
    g_assert(page >= 0 && page < links->n_pages);

    if (links->pages[page] == NULL) {
        links->pages[page] = read_page(links->version, page);
    }

    *n_links = links->pages[page]->len;
    return (const PageLink *)links->pages[page]->data;
}

static GArray *read_page(DocumentVersion *version, int page)
{
    GArray *entries = document_version_links(version, page);

    g_array_sort(entries, compare_reading_order);

    return entries;
}

/* Highest top edge first, then leftmost left edge */
static gint compare_reading_order(gconstpointer left, gconstpointer right)
{
    const PageRect *a = &((const PageLink *)left)->area;
    const PageRect *b = &((const PageLink *)right)->area;

    if (a->y1 != b->y1) {
        return a->y1 < b->y1 ? -1 : 1;
    }
    if (a->x1 != b->x1) {
        return a->x1 < b->x1 ? -1 : 1;
    }
    return 0;
}
