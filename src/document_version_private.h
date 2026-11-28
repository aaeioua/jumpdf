/* For tests */

#pragma once

#include "document_version.h"

struct _PopplerDest;

void document_version_hold(DocumentVersion *version);
void document_version_release(DocumentVersion *version);

PageTarget document_version_resolve_dest(DocumentVersion *version,
    const struct _PopplerDest *dest);
