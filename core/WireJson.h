// RX-13: one reader for the line format in WIRE.md. The extraction used to exist twice (the replay and the scorer) and
// RX-13's driver would have made it three. It is the same twenty lines each time: the wire is machine-written by one
// writer, so the shape is known and a full parser would be more code than the contract needs -- but written once.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <string>

namespace llt::tap::wire
{
    // `"key":"value"` for text, `"key":123` for numeric, from one line of WIRE.md section 1 or 2. False when the line
    // does not carry the field, which the callers turn into "ignored", never into a guess.
    inline bool Field(const std::string &line, const char *key, std::string &value, const bool numeric = false)
    {
        const std::string quoted = std::string("\"") + key + "\":";
        const auto at = line.find(quoted);
        if (at == std::string::npos) return false;

        std::size_t cursor = at + quoted.size();
        if (numeric)
        {
            const auto end = line.find_first_of(",}", cursor);
            if (end == std::string::npos) return false;
            value = line.substr(cursor, end - cursor);
            return !value.empty();
        }

        if (cursor >= line.size() || line[cursor] != '"') return false;
        ++cursor;

        value.clear();
        while (cursor < line.size())
        {
            const char character = line[cursor++];
            if (character == '"') return true;
            if (character != '\\')
            {
                value += character;
                continue;
            }

            if (cursor >= line.size()) return false;
            switch (line[cursor++])
            {
            case '"': value += '"'; break;
            case '\\': value += '\\'; break;
            case '/': value += '/'; break;
            case 'n': value += '\n'; break;
            case 'r': value += '\r'; break;
            case 't': value += '\t'; break;
            case 'u':
            {
                if (cursor + 4 > line.size()) return false;
                const auto code = std::strtoul(line.substr(cursor, 4).c_str(), nullptr, 16);
                cursor += 4;
                // UTF-16 escape to UTF-8. Only the BMP is handled, which is all our own writer produces for control
                // characters; raw high bytes in the file are already UTF-8 and never reach this branch.
                if (code < 0x80) value += static_cast<char>(code);
                else if (code < 0x800)
                {
                    value += static_cast<char>(0xC0 | (code >> 6));
                    value += static_cast<char>(0x80 | (code & 0x3F));
                }
                else
                {
                    value += static_cast<char>(0xE0 | (code >> 12));
                    value += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                    value += static_cast<char>(0x80 | (code & 0x3F));
                }
                break;
            }
            default: return false;
            }
        }
        return false;
    }
} // namespace llt::tap::wire
