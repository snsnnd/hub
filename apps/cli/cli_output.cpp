#include "cli_output.hpp"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>

namespace hub::cli {

Json::Value ParseJson(const std::string& text, const char* context) {
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["strictRoot"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value value;
    std::string errors;
    if (!reader->parse(text.data(), text.data() + text.size(), &value, &errors)) {
        throw CliError(1, "BAD_RESPONSE",
                       std::string("Cannot parse server response (") + context + "): " + errors);
    }
    return value;
}

std::string Serialize(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}

std::string PrettyJson(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "  ";
    return Json::writeString(builder, value);
}

Json::Value Object() {
    return Json::Value(Json::objectValue);
}

std::string CompactJson(const Json::Value& value) {
    return Serialize(value);
}

std::string Render(const Json::Value& value) {
    switch (value.type()) {
        case Json::nullValue:
            return "-";
        case Json::intValue:
        case Json::uintValue:
            return std::to_string(value.asInt64());
        case Json::booleanValue:
            return value.asBool() ? "true" : "false";
        case Json::realValue: {
            std::ostringstream stream;
            stream << value.asDouble();
            return stream.str();
        }
        case Json::stringValue:
            return value.asString();
        case Json::arrayValue: {
            std::string output = "[";
            for (Json::ArrayIndex index = 0; index < value.size(); ++index) {
                if (index != 0) {
                    output += ", ";
                }
                output += Render(value[index]);
            }
            return output + "]";
        }
        case Json::objectValue:
            return CompactJson(value);
    }
    return "-";
}

namespace {

int DisplayWidth(std::string_view text) {
    int width = 0;
    for (std::size_t offset = 0; offset < text.size();) {
        const auto lead = static_cast<unsigned char>(text[offset]);
        std::size_t length = 1;
        std::uint32_t point = lead;
        if (lead >= 0xF0) {
            length = 4;
            point = lead & 0x07U;
        } else if (lead >= 0xE0) {
            length = 3;
            point = lead & 0x0FU;
        } else if (lead >= 0xC0) {
            length = 2;
            point = lead & 0x1FU;
        }
        for (std::size_t index = 1; index < length && offset + index < text.size(); ++index) {
            point = (point << 6) | (static_cast<unsigned char>(text[offset + index]) & 0x3FU);
        }
        offset += length;
        const bool wide = point >= 0x1100 &&
                          (point <= 0x115F || (point >= 0x2E80 && point <= 0xA4CF) ||
                           (point >= 0xAC00 && point <= 0xD7A3) || (point >= 0xF900 && point <= 0xFAFF) ||
                           (point >= 0xFE30 && point <= 0xFE6F) || (point >= 0xFF00 && point <= 0xFF60) ||
                           (point >= 0xFFE0 && point <= 0xFFE6) || (point >= 0x20000 && point <= 0x3FFFD));
        width += wide ? 2 : 1;
    }
    return width;
}

}

Column Cell(const char* key) {
    std::string header(key);
    std::transform(header.begin(), header.end(), header.begin(),
                   [](unsigned char value) { return static_cast<char>(std::toupper(value)); });
    return {header, [key](const Json::Value& item) { return Render(item[key]); }};
}

void PrintTable(const std::vector<Column>& columns, const Json::Value& items) {
    std::vector<std::vector<std::string>> rows;
    for (const auto& item : items) {
        std::vector<std::string> row;
        row.reserve(columns.size());
        for (const auto& column : columns) {
            row.push_back(column.cell(item));
        }
        rows.push_back(std::move(row));
    }
    std::vector<int> widths;
    widths.reserve(columns.size());
    for (std::size_t index = 0; index < columns.size(); ++index) {
        int width = DisplayWidth(columns[index].header);
        for (const auto& row : rows) {
            width = std::max(width, DisplayWidth(row[index]));
        }
        widths.push_back(width);
    }
    const auto print = [&](const std::vector<std::string>& cells) {
        std::string line;
        for (std::size_t index = 0; index < cells.size(); ++index) {
            if (index != 0) {
                line += "  ";
            }
            line += cells[index];
            const int padding = widths[index] - DisplayWidth(cells[index]);
            if (padding > 0) {
                line.append(static_cast<std::size_t>(padding), ' ');
            }
        }
        while (!line.empty() && line.back() == ' ') {
            line.pop_back();
        }
        std::cout << line << '\n';
    };
    std::vector<std::string> headers;
    headers.reserve(columns.size());
    for (const auto& column : columns) {
        headers.push_back(column.header);
    }
    print(headers);
    for (const auto& row : rows) {
        print(row);
    }
    if (rows.empty()) {
        std::cout << "(empty)\n";
    }
}

void PrintPaging(const Json::Value& page, const char* key) {
    if (!page.isMember(key)) {
        return;
    }
    const Json::Value& value = page[key];
    std::cout << key << ": "
              << (value.isNull() || value.isString() && value.asString().empty() ? "-" : Render(value))
              << '\n';
}

}
