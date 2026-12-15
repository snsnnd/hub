#pragma once

#include "cli_error.hpp"

#include <json/json.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hub::cli {

Json::Value ParseJson(const std::string& text, const char* context);
std::string Serialize(const Json::Value& value);
std::string PrettyJson(const Json::Value& value);
Json::Value Object();
std::string CompactJson(const Json::Value& value);
std::string Render(const Json::Value& value);

struct Column {
    std::string header;
    std::function<std::string(const Json::Value&)> cell;
};

Column Cell(const char* key);
void PrintTable(const std::vector<Column>& columns, const Json::Value& items);
void PrintPaging(const Json::Value& page, const char* key);

}
