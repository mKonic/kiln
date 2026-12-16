#pragma once

#include <string_view>

namespace kiln::media::detail {
    enum class DrmConstructorFailure { None, NotProvisioned, ResourceBusy };

    // Android 14 can throw from JNI while constructing these two MediaDrm exceptions.
    // Match only the exact exception type and constructor descriptors from Media3's DrmUtil.
    inline DrmConstructorFailure DetectDrmConstructorFailure(int api, std::string_view type, std::string_view message) {
        using Failure = DrmConstructorFailure;
        if (api != 34 || type != "java.lang.NoSuchMethodError") return Failure::None;
        if (message.contains("Landroid/media/NotProvisionedException;.<init>(")) return Failure::NotProvisioned;
        if (message.contains("Landroid/media/ResourceBusyException;.<init>(")) return Failure::ResourceBusy;
        return Failure::None;
    }
}
