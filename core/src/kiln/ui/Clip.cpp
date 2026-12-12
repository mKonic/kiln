#include "kiln/ui/Clip.h"

namespace kiln::ui {
    ClipEntry ClipEntry::WithText(std::string plainText, std::optional<std::string> html) {
        ClipEntry entry;
        entry.clipMetadata = { "plain text", { html ? "text/html" : "text/plain" } };
        entry.items.push_back({ std::move(plainText), std::move(html), std::nullopt });
        return entry;
    }

    ClipEntry ClipEntry::WithUrl(std::string url, std::optional<std::string> plainText, std::optional<std::string> html) {
        ClipEntry entry;
        entry.clipMetadata = { "URL", { "text/uri-list", "text/plain" } };
        if (html) entry.clipMetadata.mimeTypes.push_back("text/html");
        if (!plainText) plainText = url;
        entry.items.push_back({ std::move(plainText), std::move(html), std::move(url) });
        return entry;
    }

    std::optional<std::string> ClipEntry::ReadText() const {
        if (!clipMetadata.HasText()) return std::nullopt;
        if (clipMetadata.HasPlainText()) if (auto text = ReadPlainText()) return text;
        if (auto html = ReadHtml()) return html;
        return ReadUrl();
    }
    std::optional<std::string> ClipEntry::ReadPlainText() const {
        return items.empty() ? std::nullopt : items.front().text;
    }
    std::optional<std::string> ClipEntry::ReadHtml() const {
        return !items.empty() && clipMetadata.HasHtml() ? items.front().htmlText : std::nullopt;
    }
    std::optional<std::string> ClipEntry::ReadUrl() const {
        return !items.empty() && clipMetadata.HasUrl() ? items.front().uri : std::nullopt;
    }
}
