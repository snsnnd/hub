#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <map>

namespace hub::transport {

std::string LowerAscii(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return result;
}

std::string TrimAscii(std::string_view value) {
    std::size_t start{};
    while (start < value.size() && (value[start] == ' ' || value[start] == '\t')) ++start;
    std::size_t end = value.size();
    while (end > start && (value[end - 1] == ' ' || value[end - 1] == '\t')) --end;
    return std::string(value.substr(start, end - start));
}

struct MultipartPart {
    std::string name;
    std::string filename;
    bool has_filename{};
    std::string content_type;
    std::string transfer_encoding;
    std::string_view content;
};

std::string MultipartBoundary(std::string_view content_type) {
    const auto lowered = LowerAscii(content_type);
    constexpr std::string_view prefix = "multipart/form-data";
    if (lowered.rfind(prefix, 0) != 0) {
        throw ApiError(415, "UNSUPPORTED_MEDIA_TYPE", "Content-Type must be multipart/form-data");
    }
    constexpr std::string_view marker = "boundary=";
    const auto position = lowered.find(marker);
    if (position == std::string::npos) Invalid("multipart boundary is required");
    const std::string_view rest = content_type.substr(position + marker.size());
    std::string boundary;
    if (!rest.empty() && rest.front() == '"') {
        const auto end = rest.find('"', 1);
        if (end == std::string_view::npos) Invalid("Malformed multipart boundary");
        boundary = std::string(rest.substr(1, end - 1));
    } else {
        boundary = TrimAscii(rest.substr(0, rest.find(';')));
    }
    if (boundary.empty() || boundary.size() > 70) Invalid("Malformed multipart boundary");
    return boundary;
}

std::optional<std::string> DispositionParam(std::string_view value, std::string_view name) {
    const auto lowered = LowerAscii(value);
    std::string needle(name);
    needle.push_back('=');
    std::size_t position{};
    for (;;) {
        position = lowered.find(needle, position);
        if (position == std::string::npos) return std::nullopt;
        const char previous = position == 0 ? ';' : lowered[position - 1];
        if (previous == ';' || previous == ' ' || previous == '\t') break;
        position += 1;
    }
    const std::string_view rest = value.substr(position + needle.size());
    if (!rest.empty() && rest.front() == '"') {
        const auto end = rest.find('"', 1);
        if (end == std::string_view::npos) Invalid("Malformed multipart header");
        return std::string(rest.substr(1, end - 1));
    }
    return TrimAscii(rest.substr(0, rest.find(';')));
}

void ParsePartHeaders(std::string_view headers, MultipartPart& part) {
    std::size_t start{};
    while (start < headers.size()) {
        auto end = headers.find("\r\n", start);
        if (end == std::string_view::npos) end = headers.size();
        const auto line = headers.substr(start, end - start);
        start = end + 2;
        if (line.empty()) continue;
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) Invalid("Malformed multipart part header");
        const auto key = LowerAscii(TrimAscii(line.substr(0, colon)));
        const auto value = line.substr(colon + 1);
        if (key == "content-disposition") {
            const auto name = DispositionParam(value, "name");
            if (!name) Invalid("Multipart part requires a name");
            part.name = *name;
            const auto filename = DispositionParam(value, "filename");
            if (filename) {
                part.filename = *filename;
                part.has_filename = true;
            }
        } else if (key == "content-type") {
            part.content_type = TrimAscii(value);
        } else if (key == "content-transfer-encoding") {
            part.transfer_encoding = LowerAscii(TrimAscii(value));
        }
    }
}

std::vector<MultipartPart> ParseMultipart(std::string_view body, const std::string& boundary) {
    const std::string delimiter = "--" + boundary;
    std::vector<MultipartPart> parts;
    auto position = body.find(delimiter);
    if (position == std::string_view::npos) Invalid("Malformed multipart body");
    position += delimiter.size();
    while (position <= body.size()) {
        if (body.size() - position >= 2 && body.substr(position, 2) == "--") return parts;
        if (body.size() - position < 2 || body.substr(position, 2) != "\r\n") {
            Invalid("Malformed multipart body");
        }
        position += 2;
        const auto header_end = body.find("\r\n\r\n", position);
        if (header_end == std::string_view::npos) Invalid("Malformed multipart body");
        const auto next = body.find("\r\n" + delimiter, header_end + 4);
        if (next == std::string_view::npos) Invalid("Malformed multipart body");
        MultipartPart part;
        ParsePartHeaders(body.substr(position, header_end - position), part);
        part.content = body.substr(header_end + 4, next - (header_end + 4));
        parts.push_back(std::move(part));
        if (parts.size() > 16) Invalid("Too many multipart parts");
        position = next + 2 + delimiter.size();
    }
    Invalid("Malformed multipart body");
}

bool IsAttachmentUploadPath(std::string_view path) {
    constexpr std::string_view prefix = "/api/v1/repositories/";
    constexpr std::string_view suffix = "/attachments";
    if (path.size() != prefix.size() + 36 + suffix.size()) return false;
    if (path.rfind(prefix, 0) != 0) return false;
    if (path.substr(path.size() - suffix.size()) != suffix) return false;
    return IsUuid(path.substr(prefix.size(), 36));
}

std::string PercentEncode(std::string_view value) {
    static const char hex[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size());
    for (const unsigned char byte : value) {
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' || byte == '_' || byte == '~') {
            result.push_back(static_cast<char>(byte));
        } else {
            result.push_back('%');
            result.push_back(hex[byte >> 4]);
            result.push_back(hex[byte & 0x0f]);
        }
    }
    return result;
}

std::string AttachmentDisposition(std::string_view name) {
    std::string fallback;
    for (const unsigned char byte : name) {
        const bool printable = byte >= 0x20 && byte < 0x7f && byte != '"' && byte != '\\';
        fallback.push_back(printable ? static_cast<char>(byte) : '_');
    }
    if (fallback.empty()) fallback = "attachment";
    return "attachment; filename=\"" + fallback + "\"; filename*=UTF-8''" + PercentEncode(name);
}

drogon::HttpResponsePtr DispatchAttachmentUpload(Application& application,
                                                 const drogon::HttpRequestPtr& request,
                                                 const std::string& id,
                                                 const std::string& request_id) {
    if (request->body().size() > kMaxTransportBodySize) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "Attachment request exceeds 128 MiB");
    }
    const auto token = Token(request);
    const auto boundary = MultipartBoundary(request->getHeader("content-type"));
    const auto parts = ParseMultipart(request->body(), boundary);
    std::map<std::string, std::string> fields;
    const MultipartPart* file = nullptr;
    for (const auto& part : parts) {
        if (part.has_filename) {
            if (file) Invalid("Exactly one file part is allowed");
            if (part.name != "file") Invalid("File part must be named file");
            file = &part;
            continue;
        }
        if (part.name != "kind" && part.name != "display_name") {
            Invalid("Unknown multipart field: " + part.name);
        }
        if (!fields.emplace(part.name, TrimAscii(part.content)).second) {
            Invalid("Duplicate multipart field: " + part.name);
        }
    }
    if (!file) Invalid("A file part named file is required");
    if (!file->transfer_encoding.empty() && file->transfer_encoding != "binary") {
        Invalid("Content-Transfer-Encoding must be binary");
    }
    const auto kind_iterator = fields.find("kind");
    const auto name_iterator = fields.find("display_name");
    auto display_name = name_iterator == fields.end() ? std::string{} : name_iterator->second;
    if (display_name.empty()) display_name = file->filename;
    if (display_name.empty()) Invalid("display_name or filename is required");
    const auto content_type = file->content_type.empty()
                                  ? std::string("application/octet-stream")
                                  : file->content_type;
    const auto attachment = application.CreateAttachment(
        token, id, kind_iterator == fields.end() ? std::string{} : kind_iterator->second,
        display_name, content_type, file->content);
    auto response = JsonResponse(AttachmentJson(attachment), 201, request_id);
    response->addHeader("Location", "/api/v1/attachments/" + attachment.id);
    return response;
}

std::optional<drogon::HttpResponsePtr> DispatchAttachmentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts) {
    const auto method = request->method();
    // Resumable chunked upload endpoints:
    //   POST  /api/v1/repositories/:id/attachments/uploads
    //   GET   /api/v1/repositories/:id/attachments/uploads/:upload_id
    //   PATCH /api/v1/repositories/:id/attachments/uploads/:upload_id
    //   POST  /api/v1/repositories/:id/attachments/uploads/:upload_id/complete
    if (parts.size() >= 6 && parts[2] == "repositories" && IsUuid(parts[3]) &&
        parts[4] == "attachments" && parts[5] == "uploads") {
        const auto token = Token(request);
        const auto& repo_id = parts[3];
        if (parts.size() == 6 && method == drogon::Post) {
            const auto body = ParseObject(request, {"display_name", "content_type", "total_size"});
            const auto display_name = RequiredString(body, "display_name");
            const auto content_type = OptionalString(body, "content_type")
                                          .value_or("application/octet-stream");
            if (!body.isMember("total_size") || !body["total_size"].isInt64()) {
                Invalid("total_size must be an integer");
            }
            const auto session = application.InitAttachmentUpload(
                token, repo_id, display_name, content_type, body["total_size"].asInt64());
            Json::Value resp(Json::objectValue);
            resp["upload_id"] = session.upload_id;
            resp["uploaded_bytes"] = Json::Int64(session.uploaded_bytes);
            resp["total_size"] = Json::Int64(session.total_size);
            resp["chunk_size"] = Json::Int64(session.chunk_size);
            resp["max_size"] = Json::Int64(session.max_size);
            return JsonResponse(resp, 201, request_id);
        }
        if (parts.size() == 7 && IsUuid(parts[6]) && method == drogon::Get) {
            const auto offset = application.GetAttachmentUploadOffset(token, repo_id, parts[6]);
            Json::Value resp(Json::objectValue);
            resp["upload_id"] = parts[6];
            resp["uploaded_bytes"] = Json::Int64(offset);
            return JsonResponse(resp, 200, request_id);
        }
        if (parts.size() == 7 && IsUuid(parts[6]) && method == drogon::Patch) {
            if (request->body().size() > kMaxChunkBodySize) {
                throw ApiError(413, "PAYLOAD_TOO_LARGE", "单个分片超过 8 MiB 上限");
            }
            const auto offset_header = request->getHeader("x-upload-offset");
            if (offset_header.empty()) Invalid("X-Upload-Offset header is required");
            std::int64_t offset = -1;
            const auto* begin = offset_header.data();
            const auto* end = begin + offset_header.size();
            const auto parsed = std::from_chars(begin, end, offset);
            if (parsed.ec != std::errc{} || parsed.ptr != end || offset < 0) {
                Invalid("X-Upload-Offset must be a non-negative integer");
            }
            const auto uploaded = application.AppendAttachmentUploadChunk(
                token, repo_id, parts[6], offset, request->body());
            Json::Value resp(Json::objectValue);
            resp["upload_id"] = parts[6];
            resp["uploaded_bytes"] = Json::Int64(uploaded);
            return JsonResponse(resp, 200, request_id);
        }
        if (parts.size() == 8 && IsUuid(parts[6]) && parts[7] == "complete" && method == drogon::Post) {
            const auto body = ParseObject(request, {"display_name", "content_type", "total_size"});
            const auto display_name = RequiredString(body, "display_name");
            const auto content_type = OptionalString(body, "content_type")
                                          .value_or("application/octet-stream");
            if (!body.isMember("total_size") || !body["total_size"].isInt64()) {
                Invalid("total_size must be an integer");
            }
            const auto attachment = application.CompleteAttachmentUpload(
                token, repo_id, parts[6], display_name, content_type, body["total_size"].asInt64());
            auto response = JsonResponse(AttachmentJson(attachment), 201, request_id);
            response->addHeader("Location", "/api/v1/attachments/" + attachment.id);
            return response;
        }
    }
    if (method == drogon::Get && IsAttachmentUploadPath(path)) {
        const auto token = Token(request);
        const auto limit = Limit(request, {"deleted"});
        const auto& params = request->getParameters();
        const auto deleted_it = params.find("deleted");
        if (deleted_it != params.end() && deleted_it->second != "true" && deleted_it->second != "false") {
            Invalid("deleted must be true or false");
        }
        const bool deleted = deleted_it != params.end() && deleted_it->second == "true";
        return JsonResponse(PageJson(application.ListAttachments(
            token, path.substr(21, 36), limit, Cursor(request), deleted), AttachmentJson),
            200, request_id);
    }
    if (method == drogon::Post && IsAttachmentUploadPath(path)) {
        return DispatchAttachmentUpload(application, request, path.substr(21, 36), request_id);
    }
    if (parts.size() >= 4 && parts[2] == "attachments" && IsUuid(parts[3])) {
        const auto token = Token(request);
        const auto& id = parts[3];
        if (parts.size() == 5 && parts[4] == "restore" && method == drogon::Post) {
            return EntityResponse(application.RestoreAttachment(token, id, Version(request)), AttachmentJson,
                                  200, request_id);
        }
        if (parts.size() == 5 && parts[4] == "permanent" && method == drogon::Delete) {
            application.PurgeAttachment(token, id);
            return NoContent(request_id);
        }
        if (parts.size() == 5 && parts[4] == "content" && method == drogon::Get) {
                auto content = application.OpenAttachmentContent(token, id);
                if (!std::filesystem::is_regular_file(content.path)) {
                    throw ApiError(503, "STORAGE_UNAVAILABLE", "附件对象不存在");
                }
                auto response = drogon::HttpResponse::newFileResponse(
                    content.path.string(), "", drogon::CT_CUSTOM);
                response->setContentTypeString(content.attachment.content_type);
                response->addHeader("Content-Disposition",
                                    AttachmentDisposition(content.attachment.display_name));
                response->addHeader("Cache-Control", "no-store");
                response->addHeader("X-Request-Id", request_id);
                return response;
            }
            if (parts.size() == 4 && method == drogon::Get) {
                return EntityResponse(application.GetAttachment(token, id), AttachmentJson, 200,
                                      request_id);
            }
            if (parts.size() == 4 && method == drogon::Delete) {
                application.DeleteAttachment(token, id, Version(request));
                return NoContent(request_id);
            }
    }
    return std::nullopt;
}

}  // namespace hub::transport
