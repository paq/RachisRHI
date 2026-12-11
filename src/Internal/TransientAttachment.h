#pragma once
#include "Internal/TextureFormatRules.h"
#include "Rachis/Error.h"
#include "Rachis/Rendering.h"

namespace rachis::detail
{
    [[nodiscard]] inline Status validateTransientActions(LoadOperation load, StoreOperation store)
    {
        if (load == LoadOperation::load || store != StoreOperation::discard)
            return std::unexpected(Error{ErrorCode::invalidArgument,
                                         0,
                                         "Transient attachments must clear or discard on load and discard on store."});
        return {};
    }

    [[nodiscard]] inline Status validateTransientActions(const DepthStencilAttachment& attachment, Format format)
    {
        if (formatHasDepth(format))
            if (auto valid = validateTransientActions(attachment.depthLoadOperation, attachment.depthStoreOperation);
                !valid)
                return valid;
        if (formatHasStencil(format))
            return validateTransientActions(attachment.stencilLoadOperation, attachment.stencilStoreOperation);
        return {};
    }
} // namespace rachis::detail
