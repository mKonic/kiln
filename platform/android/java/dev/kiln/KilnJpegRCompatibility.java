/*
 * Copyright 2025 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package dev.kiln;

import java.util.Set;

/** Pinned CameraX PixelJpegRSupportedQuirk, using the KnownIssues.KI_398591036 data. */
final class KilnJpegRCompatibility {
    private KilnJpegRCompatibility() {}

    private static final Set<String> FIXED_FINGERPRINTS = Set.of(
        "google/blazer/blazer:16/BD3A.250721.001.B7/13955164:user/release-keys",
        "google/caiman/caiman:16/BP3A.250905.014/13873947:user/release-keys",
        "google/comet/comet:16/BP3A.250905.014/13873947:user/release-keys",
        "google/frankel/frankel:16/BD3A.250721.001.B7/13955164:user/release-keys",
        "google/komodo/komodo:16/BP3A.250905.014/13873947:user/release-keys",
        "google/mustang/mustang:16/BD3A.250721.001.B7/13955164:user/release-keys",
        "google/tokay/tokay:16/BP3A.250905.014/13873947:user/release-keys",
        "google/blazer/blazer:16/BD3A.251005.003.W3/14147046:user/release-keys",
        "google/blazer/blazer:16/BD3A.251005.003.J5/14147083:user/release-keys",
        "google/caiman/caiman:16/BP3A.251005.004.B1/14042072:user/release-keys",
        "google/comet/comet:16/BP3A.251005.004.B1/14042072:user/release-keys",
        "google/frankel/frankel:16/BD3A.251005.003.W3/14147046:user/release-keys",
        "google/frankel/frankel:16/BD3A.251005.003.J5/14147083:user/release-keys",
        "google/komodo/komodo:16/BP3A.251005.004.B1/14042072:user/release-keys",
        "google/mustang/mustang:16/BD3A.251005.003.J5/14147083:user/release-keys",
        "google/mustang/mustang:16/BD3A.251005.003.W3/14147046:user/release-keys",
        "google/rango/rango:16/BD3A.251005.003.W3/14147046:user/release-keys",
        "google/rango/rango:16/BD3A.251005.003.J5/14147083:user/release-keys",
        "google/tokay/tokay:16/BP3A.251005.004.B1/14042072:user/release-keys",
        "google/blazer/blazer:16/BD3A.251105.010.E1/14337626:user/release-keys",
        "google/blazer/blazer:16/BD3A.251105.010.F1/14341671:user/release-keys",
        "google/blazer/blazer:16/BD3A.251105.010.J3/14341896:user/release-keys",
        "google/caiman/caiman:16/BP3A.251105.015/14339231:user/release-keys",
        "google/comet/comet:16/BP3A.251105.015/14339231:user/release-keys",
        "google/frankel/frankel:16/BD3A.251105.010.E1/14337626:user/release-keys",
        "google/frankel/frankel:16/BD3A.251105.010.F1/14341671:user/release-keys",
        "google/frankel/frankel:16/BD3A.251105.010.J3/14341896:user/release-keys",
        "google/komodo/komodo:16/BP3A.251105.015/14339231:user/release-keys",
        "google/mustang/mustang:16/BD3A.251105.010.E1/14337626:user/release-keys",
        "google/mustang/mustang:16/BD3A.251105.010.F1/14341671:user/release-keys",
        "google/mustang/mustang:16/BD3A.251105.010.J3/14341896:user/release-keys",
        "google/rango/rango:16/BD3A.251105.010.E1/14337626:user/release-keys",
        "google/rango/rango:16/BD3A.251105.010.F1/14341671:user/release-keys",
        "google/rango/rango:16/BD3A.251105.010.J3/14341896:user/release-keys",
        "google/tokay/tokay:16/BP3A.251105.015/14339231:user/release-keys",
        "google/blazer/blazer:16/BD4A.251205.006.A1/14402117:user/release-keys",
        "google/blazer/blazer:16/BD4A.251205.006/14401865:user/release-keys",
        "google/blazer/blazer:16/BP4A.251205.006.C1/14402245:user/release-keys",
        "google/caiman/caiman:16/BP4A.251205.006.A1/14402117:user/release-keys",
        "google/caiman/caiman:16/BP4A.251205.006/14401865:user/release-keys",
        "google/comet/comet:16/BD4A.251205.006.A1/14402117:user/release-keys",
        "google/comet/comet:16/BD4A.251205.006/14401865:user/release-keys",
        "google/frankel/frankel:16/BD4A.251205.006.A1/14402117:user/release-keys",
        "google/frankel/frankel:16/BD4A.251205.006/14401865:user/release-keys",
        "google/frankel/frankel:16/BP4A.251205.006.C1/14402245:user/release-keys",
        "google/komodo/komodo:16/BP4A.251205.006.A1/14402117:user/release-keys",
        "google/komodo/komodo:16/BP4A.251205.006/14401865:user/release-keys",
        "google/mustang/mustang:16/BD4A.251205.006.A1/14402117:user/release-keys",
        "google/mustang/mustang:16/BD4A.251205.006/14401865:user/release-keys",
        "google/mustang/mustang:16/BP4A.251205.006.C1/14402245:user/release-keys",
        "google/rango/rango:16/BD4A.251205.006.A1/14402117:user/release-keys",
        "google/rango/rango:16/BP4A.251205.006.C1/14402245:user/release-keys",
        "google/rango/rango:16/BD4A.251205.006/14401865:user/release-keys",
        "google/tokay/tokay:16/BP4A.251205.006.A1/14402117:user/release-keys",
        "google/tokay/tokay:16/BP4A.251205.006/14401865:user/release-keys");

    static boolean isSupported(String brand, String fingerprint, boolean backportedFix) {
        return !"google".equals(brand) || backportedFix || FIXED_FINGERPRINTS.contains(fingerprint);
    }
}
