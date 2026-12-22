// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).
//
// MiniJson.hpp — Minimal, zero-dependency, locale-independent JSON parser for
// loading model weights, timing statistics, and pattern library metadata off
// the audio thread.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace groovemind
{

class JsonValue
{
public:
    enum class Type : uint8_t
    {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object
    };

    using Array  = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;

    JsonValue() noexcept = default;
    explicit JsonValue(bool b) noexcept : type_(Type::Bool), boolVal_(b) {}
    explicit JsonValue(double d) noexcept : type_(Type::Number), numVal_(d) {}
    explicit JsonValue(std::string s) : type_(Type::String), strVal_(std::move(s)) {}
    explicit JsonValue(Array a) : type_(Type::Array), arrVal_(std::move(a)) {}
    explicit JsonValue(Object o) : type_(Type::Object), objVal_(std::move(o)) {}

    Type type() const noexcept { return type_; }
    bool isNull() const noexcept { return type_ == Type::Null; }
    bool isBool() const noexcept { return type_ == Type::Bool; }
    bool isNumber() const noexcept { return type_ == Type::Number; }
    bool isString() const noexcept { return type_ == Type::String; }
    bool isArray() const noexcept { return type_ == Type::Array; }
    bool isObject() const noexcept { return type_ == Type::Object; }

    bool asBool(bool fallback = false) const noexcept
    {
        if (type_ == Type::Bool) return boolVal_;
        if (type_ == Type::Number) return numVal_ != 0.0;
        return fallback;
    }

    double asDouble(double fallback = 0.0) const noexcept
    {
        if (type_ == Type::Number && std::isfinite(numVal_)) return numVal_;
        if (type_ == Type::Bool) return boolVal_ ? 1.0 : 0.0;
        return fallback;
    }

    float asFloat(float fallback = 0.0f) const noexcept
    {
        if (type_ == Type::Number && std::isfinite(numVal_))
        {
            const double maxF = static_cast<double>(std::numeric_limits<float>::max());
            if (numVal_ >= -maxF && numVal_ <= maxF)
                return static_cast<float>(numVal_);
            return fallback;
        }
        if (type_ == Type::Bool) return boolVal_ ? 1.0f : 0.0f;
        return fallback;
    }

    int asInt(int fallback = 0) const noexcept
    {
        if (type_ == Type::Number && std::isfinite(numVal_))
        {
            const double minI = static_cast<double>(std::numeric_limits<int>::min());
            const double maxI = static_cast<double>(std::numeric_limits<int>::max());
            if (numVal_ >= minI && numVal_ <= maxI)
                return static_cast<int>(numVal_);
            return fallback;
        }
        if (type_ == Type::Bool) return boolVal_ ? 1 : 0;
        return fallback;
    }

    const std::string& asString() const noexcept
    {
        static const std::string kEmpty;
        return type_ == Type::String ? strVal_ : kEmpty;
    }

    std::string asString(const std::string& fallback) const
    {
        return type_ == Type::String ? strVal_ : fallback;
    }

    const Array& asArray() const noexcept
    {
        static const Array kEmpty;
        return type_ == Type::Array ? arrVal_ : kEmpty;
    }

    const Object& asObject() const noexcept
    {
        static const Object kEmpty;
        return type_ == Type::Object ? objVal_ : kEmpty;
    }

    bool has(std::string_view key) const noexcept
    {
        return type_ == Type::Object && objVal_.find(key) != objVal_.end();
    }

    const JsonValue& get(std::string_view key) const noexcept
    {
        static const JsonValue kNull;
        if (type_ != Type::Object)
            return kNull;
        const auto it = objVal_.find(key);
        return it != objVal_.end() ? it->second : kNull;
    }

    const JsonValue& operator[](std::string_view key) const noexcept { return get(key); }

private:
    Type        type_    = Type::Null;
    bool        boolVal_ = false;
    double      numVal_  = 0.0;
    std::string strVal_;
    Array       arrVal_;
    Object      objVal_;
};

class MiniJsonParser
{
public:
    static bool parse(std::string_view text, JsonValue& out)
    {
        MiniJsonParser parser(text);
        parser.skipWhitespace();
        if (!parser.parseValue(out, 0))
            return false;
        parser.skipWhitespace();
        return parser.pos_ == parser.len_;
    }

    static bool parseFile(const std::filesystem::path& filePath, JsonValue& out)
    {
        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs)
            return false;
        ifs.seekg(0, std::ios::end);
        const std::streamoff fileSize = ifs.tellg();
        if (fileSize < 0)
            return false;
        ifs.seekg(0, std::ios::beg);
        std::string content(static_cast<size_t>(fileSize), '\0');
        if (fileSize > 0 && !ifs.read(content.data(), fileSize))
            return false;
        return parse(content, out);
    }

private:
    static constexpr int kMaxDepth = 128;

    explicit MiniJsonParser(std::string_view s) noexcept
        : data_(s.data()), len_(s.size()), pos_(0) {}

    void skipWhitespace() noexcept
    {
        while (pos_ < len_)
        {
            const char c = data_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                ++pos_;
            else
                break;
        }
    }

    bool match(const char* lit, size_t n) noexcept
    {
        if (pos_ + n > len_)
            return false;
        for (size_t i = 0; i < n; ++i)
            if (data_[pos_ + i] != lit[i])
                return false;
        pos_ += n;
        return true;
    }

    bool parseValue(JsonValue& out, int depth)
    {
        if (depth > kMaxDepth || pos_ >= len_)
            return false;
        const char c = data_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"')
        {
            std::string s;
            if (!parseString(s)) return false;
            out = JsonValue(std::move(s));
            return true;
        }
        if (c == 't')
        {
            if (!match("true", 4)) return false;
            out = JsonValue(true);
            return true;
        }
        if (c == 'f')
        {
            if (!match("false", 5)) return false;
            out = JsonValue(false);
            return true;
        }
        if (c == 'n')
        {
            if (!match("null", 4)) return false;
            out = JsonValue();
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9'))
            return parseNumber(out);
        return false;
    }

    bool parseString(std::string& out)
    {
        if (pos_ >= len_ || data_[pos_] != '"')
            return false;
        ++pos_;
        out.clear();
        while (pos_ < len_)
        {
            const char c = data_[pos_++];
            if (c == '"')
                return true;
            if (static_cast<unsigned char>(c) < 0x20u)
                return false;
            if (c != '\\')
            {
                out.push_back(c);
                continue;
            }
            if (pos_ >= len_)
                return false;
            const char esc = data_[pos_++];
            switch (esc)
            {
            case '"':  out.push_back('"');  break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/');  break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u':
            {
                uint32_t cp = 0;
                if (!parseHex4(cp)) return false;
                if (cp >= 0xD800u && cp <= 0xDBFFu)
                {
                    if (pos_ + 6 <= len_ && data_[pos_] == '\\' && data_[pos_ + 1] == 'u')
                    {
                        pos_ += 2;
                        uint32_t low = 0;
                        if (!parseHex4(low) || low < 0xDC00u || low > 0xDFFFu)
                            return false;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                    else
                    {
                        return false;
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool parseHex4(uint32_t& out) noexcept
    {
        if (pos_ + 4 > len_)
            return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
        {
            const char c = data_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9')      v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        out = v;
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7Fu)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp <= 0x7FFu)
        {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else if (cp <= 0xFFFFu)
        {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    // Locale-independent JSON number parser (ignores process LC_NUMERIC).
    bool parseNumber(JsonValue& out) noexcept
    {
        bool negative = false;
        if (pos_ < len_ && data_[pos_] == '-')
        {
            negative = true;
            ++pos_;
        }
        if (pos_ >= len_)
            return false;

        double mantissa = 0.0;
        int    sigDigits = 0;
        int    expAdjust = 0;

        if (data_[pos_] == '0')
        {
            ++pos_;
            if (pos_ < len_ && data_[pos_] >= '0' && data_[pos_] <= '9')
                return false; // Leading zeros forbidden in JSON
        }
        else if (data_[pos_] >= '1' && data_[pos_] <= '9')
        {
            while (pos_ < len_ && data_[pos_] >= '0' && data_[pos_] <= '9')
            {
                const int d = data_[pos_++] - '0';
                if (sigDigits < 19)
                {
                    mantissa = mantissa * 10.0 + static_cast<double>(d);
                    ++sigDigits;
                }
                else
                {
                    ++expAdjust;
                }
            }
        }
        else
        {
            return false;
        }

        if (pos_ < len_ && data_[pos_] == '.')
        {
            ++pos_;
            if (pos_ >= len_ || data_[pos_] < '0' || data_[pos_] > '9')
                return false;
            while (pos_ < len_ && data_[pos_] >= '0' && data_[pos_] <= '9')
            {
                const int d = data_[pos_++] - '0';
                if (sigDigits < 19)
                {
                    mantissa = mantissa * 10.0 + static_cast<double>(d);
                    --expAdjust;
                    if (sigDigits > 0 || d != 0)
                        ++sigDigits;
                }
            }
        }

        int exp = 0;
        if (pos_ < len_ && (data_[pos_] == 'e' || data_[pos_] == 'E'))
        {
            ++pos_;
            bool expNeg = false;
            if (pos_ < len_ && (data_[pos_] == '+' || data_[pos_] == '-'))
            {
                expNeg = (data_[pos_] == '-');
                ++pos_;
            }
            if (pos_ >= len_ || data_[pos_] < '0' || data_[pos_] > '9')
                return false;
            while (pos_ < len_ && data_[pos_] >= '0' && data_[pos_] <= '9')
            {
                if (exp < 10000)
                    exp = exp * 10 + (data_[pos_] - '0');
                ++pos_;
            }
            if (expNeg)
                exp = -exp;
        }

        const int totalExp = exp + expAdjust;
        double value = mantissa;
        if (value != 0.0 && totalExp != 0)
        {
            if (totalExp > 308)
                return false;
            if (totalExp < -324)
                value = 0.0;
            else
                value *= std::pow(10.0, static_cast<double>(totalExp));
        }
        if (negative)
            value = -value;
        if (!std::isfinite(value))
            return false;

        out = JsonValue(value);
        return true;
    }

    bool parseArray(JsonValue& out, int depth)
    {
        ++pos_; // '['
        skipWhitespace();
        JsonValue::Array arr;
        if (pos_ < len_ && data_[pos_] == ']')
        {
            ++pos_;
            out = JsonValue(std::move(arr));
            return true;
        }
        while (pos_ < len_)
        {
            JsonValue elem;
            if (!parseValue(elem, depth))
                return false;
            arr.push_back(std::move(elem));
            skipWhitespace();
            if (pos_ >= len_)
                return false;
            if (data_[pos_] == ']')
            {
                ++pos_;
                out = JsonValue(std::move(arr));
                return true;
            }
            if (data_[pos_] != ',')
                return false;
            ++pos_;
            skipWhitespace();
        }
        return false;
    }

    bool parseObject(JsonValue& out, int depth)
    {
        ++pos_; // '{'
        skipWhitespace();
        JsonValue::Object obj;
        if (pos_ < len_ && data_[pos_] == '}')
        {
            ++pos_;
            out = JsonValue(std::move(obj));
            return true;
        }
        while (pos_ < len_)
        {
            std::string key;
            if (!parseString(key))
                return false;
            skipWhitespace();
            if (pos_ >= len_ || data_[pos_] != ':')
                return false;
            ++pos_;
            skipWhitespace();
            JsonValue val;
            if (!parseValue(val, depth))
                return false;
            obj.insert_or_assign(std::move(key), std::move(val));
            skipWhitespace();
            if (pos_ >= len_)
                return false;
            if (data_[pos_] == '}')
            {
                ++pos_;
                out = JsonValue(std::move(obj));
                return true;
            }
            if (data_[pos_] != ',')
                return false;
            ++pos_;
            skipWhitespace();
        }
        return false;
    }

    const char* data_;
    size_t      len_;
    size_t      pos_;
};

} // namespace groovemind
