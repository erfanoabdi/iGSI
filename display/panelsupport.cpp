// SPDX-License-Identifier: GPL-3.0-or-later
// panelsupport.h: the vendor's overlays, read without the framework.

#define LOG_TAG "igsi-display"

#include "panelsupport.h"

#include <android-base/properties.h>
#include <android-base/strings.h>
#include <androidfw/ApkAssets.h>
#include <androidfw/AssetManager2.h>
#include <androidfw/ResourceTypes.h>
#include <log/log.h>

#include <filesystem>
#include <string>

namespace igsi {
namespace {

using namespace android;

struct Manifest {
    std::string target;
    bool isStatic = false;
    int priority = 0;
    std::string properties, values;  // that the system must have for it to apply
};

// The <overlay> element of an APK's manifest.
bool readManifest(const ApkAssets& apk, Manifest* out) {
    auto asset = apk.GetAssetsProvider()->Open("AndroidManifest.xml", Asset::ACCESS_BUFFER);
    if (!asset) return false;
    ResXMLTree xml;
    if (xml.setTo(asset->getBuffer(true), asset->getLength(), true) != NO_ERROR) return false;
    for (;;) {
        const auto event = xml.next();
        if (event == ResXMLTree::END_DOCUMENT || event == ResXMLTree::BAD_DOCUMENT) return false;
        if (event != ResXMLTree::START_TAG) continue;
        size_t length = 0;
        const char16_t* element = xml.getElementName(&length);
        if (!element || std::u16string_view(element, length) != u"overlay") continue;
        for (size_t i = 0; i < xml.getAttributeCount(); i++) {
            const char16_t* name = xml.getAttributeName(i, &length);
            if (!name) continue;
            const std::u16string_view attribute(name, length);
            auto text = [&] {
                const char16_t* value = xml.getAttributeStringValue(i, &length);
                return value ? std::string(String8(value, length).c_str()) : std::string();
            };
            if (attribute == u"targetPackage") out->target = text();
            if (attribute == u"isStatic") out->isStatic = xml.getAttributeData(i) != 0;
            if (attribute == u"priority") out->priority = xml.getAttributeData(i);
            if (attribute == u"requiredSystemPropertyName") out->properties = text();
            if (attribute == u"requiredSystemPropertyValue") out->values = text();
        }
        return true;
    }
}

bool propertiesMatch(const Manifest& m) {
    if (m.properties.empty()) return true;
    const auto names = base::Split(m.properties, ",");
    const auto values = base::Split(m.values, ",");
    if (names.size() != values.size()) return false;
    for (size_t i = 0; i < names.size(); i++) {
        if (base::GetProperty(base::Trim(names[i]), "") != base::Trim(values[i])) return false;
    }
    return true;
}

struct Wanted {
    const char* target;
    const char* name;
    std::vector<OverlayValue> found;
};

void readOverlay(const std::string& path, int partition, std::initializer_list<Wanted*> wanted) {
    const auto apk = ApkAssets::Load(path);
    Manifest m;
    if (!apk || !readManifest(*apk, &m) || !m.isStatic || !propertiesMatch(m)) return;
    AssetManager2 assets;
    for (Wanted* w : wanted) {
        if (m.target != w->target) continue;
        const auto& packages = apk->GetLoadedArsc()->GetPackages();
        if (packages.empty() || !assets.SetApkAssets({apk})) return;
        const auto id = assets.GetResourceId(w->name, "bool", packages[0]->GetPackageName());
        if (!id.has_value()) continue;  // it says nothing of this
        const auto value = assets.GetResource(*id);
        const bool set = value.has_value() && value->type == Res_value::TYPE_INT_BOOLEAN &&
                         value->data != 0;
        ALOGI("%s: %s %s", path.c_str(), w->name, set ? "true" : "false");
        w->found.push_back({partition, m.priority, set});
    }
}

}  // namespace

PanelSupport readPanelSupport(std::initializer_list<const char*> dirs) {
    Wanted doze{"com.android.systemui", "doze_display_state_supported", {}};
    Wanted suspend{"com.android.systemui", "doze_suspend_display_state_supported", {}};
    Wanted decoupled{"android", "config_powerDecoupleAutoSuspendModeFromDisplay", {}};
    int partition = 0;
    for (const char* dir : dirs) {
        std::error_code error;  // a partition without overlays
        for (std::filesystem::recursive_directory_iterator it(dir, error), end;
             !error && it != end; it.increment(error)) {
            if (it->path().extension() == ".apk") {
                readOverlay(it->path().string(), partition, {&doze, &suspend, &decoupled});
            }
        }
        partition++;
    }
    const bool hasDoze = overlaid(doze.found), mayDecouple = overlaid(decoupled.found);
    const PanelSupport support = panelSupport(hasDoze, overlaid(suspend.found), mayDecouple);
    ALOGI("the vendor's panel: doze %d, suspend under it %d: Always-On %s", hasDoze, mayDecouple,
          !support.suspend ? "stays awake"
          : support.dozeSuspend ? "suspends in DOZE_SUSPEND"
                                : "suspends in DOZE");
    return support;
}

}  // namespace igsi
