// SPDX-License-Identifier: Apache-2.0
#include "groomlab/preview_core.h"

#include <algorithm>

namespace groomlab {

bool hasHiddenStrands(const StrandSet& strands) {
    const std::vector<float>* roles = strands.strandChannel(kPreviewChannel);
    return roles && std::any_of(roles->begin(), roles->end(), [](float r) { return r >= 1.5f; });
}

std::vector<std::size_t> coreStrands(const StrandSet& strands) {
    const PreviewCore core(strands);
    std::vector<std::size_t> out;
    out.reserve(strands.strandCount());
    for (std::size_t s = 0; s < strands.strandCount(); ++s) {
        if (core.core(s)) out.push_back(s);
    }
    return out;
}

std::vector<std::uint32_t> shownIndices(const StrandSet& strands) {
    const std::vector<float>* roles = strands.strandChannel(kPreviewChannel);
    if (!roles || !hasHiddenStrands(strands)) return {};
    std::vector<std::uint32_t> at(roles->size(), UINT32_MAX);
    std::uint32_t next = 0;
    for (std::size_t s = 0; s < roles->size(); ++s) {
        if ((*roles)[s] < 1.5f) at[s] = next++;
    }
    return at;
}

bool sameOrShown(const StrandsPtr& made, const StrandsPtr& asked) {
    if (!made || !asked) return false;
    if (made == asked) return true;
    return made->strandCount() == asked->strandCount() && made->pointCount() == asked->pointCount() &&
           made->ids().data() == asked->ids().data() && made->positions().data() == asked->positions().data() &&
           made->strandChannel(kPreviewChannel) && !asked->strandChannel(kPreviewChannel);
}

StrandsPtr shownStrands(const StrandsPtr& strands) {
    if (!strands || !strands->strandChannel(kPreviewChannel)) return strands;
    std::shared_ptr<StrandSet> out;
    if (hasHiddenStrands(*strands)) {
        const std::vector<float>& roles = *strands->strandChannel(kPreviewChannel);
        std::vector<std::size_t> kept;
        kept.reserve(roles.size());
        for (std::size_t s = 0; s < roles.size(); ++s) {
            if (roles[s] < 1.5f) kept.push_back(s);
        }
        out = std::make_shared<StrandSet>(strands->subset(kept));
    } else {
        out = std::make_shared<StrandSet>(*strands);  // its arrays shared
    }
    out->removeStrandChannel(kPreviewChannel);
    return out;
}

// The share of a render's strands each core strand stands for: 1 for a set without roles (every
// strand core); else the core share its Scatter took (coreShare: a power of two down to kCoreShare),
// the least of those above every core strand's hashed ID (each under it: previewRole). The same in
// every preview, which holds the same core.
double coreShareOf(const StrandSet& in, const PreviewCore& roles, const std::vector<std::size_t>& core) {
    // (A set without roles is core all through: never thinned, or a preview at exactly its core
    // share, every strand it holds core and shown. The hashes tell them apart: a set never thinned
    // has them up to 1, so the share below comes out 1. A thinned source keeps kCoreLeast core
    // strands at least; a set of fewer, without roles, is never one.)
    if (roles.all() && static_cast<double>(core.size()) < 0.5 * kCoreLeast) return 1.0;
    float highest = 0.0f;
    for (const std::size_t s : core) highest = std::max(highest, unitFloat(hash64(in.ids()[s])));
    float share = 1.0f;
    while (share * 0.5f > kCoreShare && share * 0.5f > highest) share *= 0.5f;
    if (share * 0.5f <= kCoreShare && kCoreShare > highest && share > kCoreShare) share = kCoreShare;
    return share;
}

}  // namespace groomlab
