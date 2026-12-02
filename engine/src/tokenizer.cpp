#include "loglens/tokenizer.h"

namespace loglens {
namespace {

constexpr bool is_word_char(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '.' || c == '-';
}

constexpr bool is_trim_char(char c) noexcept { return c == '.' || c == '-'; }

constexpr char to_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

}  // namespace

void Tokenizer::tokenize(std::string_view text, std::vector<std::string>& out) const {
    std::size_t i = 0;
    const std::size_t n = text.size();
    while (i < n) {
        while (i < n && !is_word_char(static_cast<unsigned char>(text[i]))) ++i;
        std::size_t start = i;
        while (i < n && is_word_char(static_cast<unsigned char>(text[i]))) ++i;
        std::size_t end = i;

        while (start < end && is_trim_char(text[start])) ++start;
        while (end > start && is_trim_char(text[end - 1])) --end;

        const std::size_t len = end - start;
        if (len < options_.min_length || len > options_.max_length) continue;

        std::string term(len, '\0');
        for (std::size_t k = 0; k < len; ++k) term[k] = to_lower(text[start + k]);
        out.push_back(std::move(term));
    }
}

std::vector<std::string> Tokenizer::tokenize(std::string_view text) const {
    std::vector<std::string> out;
    tokenize(text, out);
    return out;
}

std::string Tokenizer::normalize(std::string_view term) const {
    std::vector<std::string> parts;
    tokenize(term, parts);
    // A query term must map to exactly one indexed term; "foo bar" is two.
    if (parts.size() != 1) return {};
    return std::move(parts.front());
}

}  // namespace loglens
