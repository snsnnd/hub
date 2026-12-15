#include "knowledge/index.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"
#include "repository/git.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

namespace hub::knowledge {
namespace {

constexpr std::size_t kMaxBodyBytes = 64 * 1024;
constexpr std::size_t kMaxPages = 2000;
constexpr std::size_t kMaxDirectories = 200;
constexpr std::size_t kMaxSnippetBytes = 240;
constexpr std::size_t kMaxWarningBytes = 512;

struct Document {
    std::string path;
    std::string title;
    std::string blob_oid;
    std::int64_t size{};
    std::string body;
};

struct Entry {
    std::string path;
    std::string name;
    std::string oid;
    std::int64_t size{};
};

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return value;
}

std::string Trim(std::string_view value) {
    std::size_t start{};
    while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start]))) ++start;
    std::size_t end = value.size();
    while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return std::string(value.substr(start, end - start));
}

std::string NameOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string DirectoryOf(const std::string& path) {
    const auto slash = path.rfind('/');
    return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

std::string ExtensionOf(const std::string& path) {
    const auto name = NameOf(path);
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return {};
    return Lower(name.substr(dot + 1));
}

bool ValidUtf8(std::string_view input) {
    for (std::size_t offset = 0; offset < input.size();) {
        const auto first = static_cast<unsigned char>(input[offset++]);
        if (first < 0x80) continue;
        const int remaining = first >= 0xC2 && first <= 0xDF ? 1 :
                              first >= 0xE0 && first <= 0xEF ? 2 :
                              first >= 0xF0 && first <= 0xF4 ? 3 : -1;
        if (remaining < 0 || input.size() - offset < static_cast<std::size_t>(remaining)) return false;
        std::uint32_t point = first & ((1U << (6 - remaining)) - 1);
        for (int index = 0; index < remaining; ++index) {
            const auto next = static_cast<unsigned char>(input[offset++]);
            if ((next & 0xC0) != 0x80) return false;
            point = (point << 6) | (next & 0x3F);
        }
        const std::uint32_t minimum = remaining == 1 ? 0x80 : remaining == 2 ? 0x800 : 0x10000;
        if (point < minimum || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) return false;
    }
    return true;
}

std::size_t Codepoints(std::string_view value) {
    std::size_t count{};
    for (const char byte : value) {
        if ((static_cast<unsigned char>(byte) & 0xC0) != 0x80) ++count;
    }
    return count;
}

std::string Utf8Prefix(const std::string& value, std::size_t limit) {
    if (value.size() <= limit) return value;
    auto end = limit;
    while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80) --end;
    return value.substr(0, end);
}

std::string FirstHeading(const std::string& content) {
    std::size_t start{};
    while (start < content.size() && start <= 4096) {
        auto end = content.find('\n', start);
        if (end == std::string::npos) end = content.size();
        std::string_view line(content.data() + start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.rfind("# ", 0) == 0) {
            auto title = Trim(line.substr(2));
            if (!title.empty()) return Utf8Prefix(title, 200);
        }
        start = end + 1;
    }
    return {};
}

std::string PlainText(const std::string& content) {
    std::string output;
    output.reserve(std::min<std::size_t>(content.size(), kMaxBodyBytes));
    bool fenced{};
    std::size_t start{};
    while (start < content.size() && output.size() < kMaxBodyBytes) {
        auto end = content.find('\n', start);
        if (end == std::string::npos) end = content.size();
        std::string_view line(content.data() + start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.rfind("```", 0) == 0) {
            fenced = !fenced;
            start = end + 1;
            continue;
        }
        if (!fenced) {
            while (!line.empty() && (line.front() == '#' || line.front() == '>')) line.remove_prefix(1);
            while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
            std::string cleaned;
            cleaned.reserve(line.size());
            for (std::size_t index = 0; index < line.size(); ++index) {
                if (line[index] == '`') continue;
                if ((line[index] == '*' || line[index] == '_') && index + 1 < line.size() &&
                    line[index + 1] == line[index]) {
                    ++index;
                    continue;
                }
                cleaned.push_back(line[index]);
            }
            if (!cleaned.empty()) {
                output += cleaned;
                output.push_back('\n');
            }
        }
        start = end + 1;
    }
    if (output.size() > kMaxBodyBytes) {
        output.resize(kMaxBodyBytes);
        while (!output.empty() && (static_cast<unsigned char>(output.back()) & 0xC0) == 0x80) {
            output.pop_back();
        }
        if (!output.empty() && static_cast<unsigned char>(output.back()) >= 0xC0) output.pop_back();
    }
    return output;
}

std::string Snippet(const std::string& body, const std::string& query) {
    if (body.empty()) return {};
    auto position = body.find(query);
    std::size_t offset{};
    if (position != std::string::npos && position > 60) {
        offset = position - 60;
    }
    std::string text = body.substr(offset);
    if (text.size() > kMaxSnippetBytes) {
        text = Utf8Prefix(text, kMaxSnippetBytes);
    }
    if (position != std::string::npos && position >= offset &&
        position + query.size() <= offset + text.size()) {
        const auto relative = position - offset;
        text = text.substr(0, relative) + "[" + query + "]" + text.substr(relative + query.size());
        if (text.size() > kMaxSnippetBytes + query.size() + 2) {
            text = Utf8Prefix(text, kMaxSnippetBytes + query.size() + 2);
        }
    }
    return text;
}

std::string EscapeLike(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size() + 2);
    for (const char byte : value) {
        if (byte == '%' || byte == '_' || byte == '\\') escaped.push_back('\\');
        escaped.push_back(byte);
    }
    return escaped;
}

std::string EscapeFts(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size() + 2);
    escaped.push_back('"');
    for (const char byte : value) {
        if (byte == '"') escaped.push_back('"');
        escaped.push_back(byte);
    }
    escaped.push_back('"');
    return escaped;
}

bool Includes(const Options& options, const std::string& path) {
    const auto prefix = options.root + "/";
    if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0) return false;
    const auto extension = ExtensionOf(path);
    if (extension.empty()) return false;
    return std::find(options.extensions.begin(), options.extensions.end(), extension) !=
           options.extensions.end();
}

std::vector<Entry> CollectEntries(repository::GitService& git, const Repository& repository,
                                  const std::string& oid, const Options& options, bool& truncated) {
    std::vector<Entry> entries;
    std::vector<std::string> pending{options.root};
    std::size_t directories{};
    while (!pending.empty()) {
        auto directory = pending.back();
        pending.pop_back();
        if (++directories > kMaxDirectories) {
            truncated = true;
            break;
        }
        TreeListing listing;
        try {
            listing = git.GetTree(repository, oid, directory);
        } catch (const ApiError& error) {
            if (error.status() == 404) continue;
            throw;
        }
        for (const auto& item : listing.items) {
            if (item.type == "tree") {
                pending.push_back(item.path);
                continue;
            }
            if (item.type != "blob" || !Includes(options, item.path)) continue;
            if (entries.size() >= kMaxPages) {
                truncated = true;
                break;
            }
            entries.push_back(Entry{item.path, item.name, item.oid, item.size.value_or(0)});
        }
        if (truncated) break;
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& left, const Entry& right) { return left.path < right.path; });
    return entries;
}

std::vector<Document> CollectDocuments(repository::GitService& git, const Repository& repository,
                                       const std::string& oid, const Options& options,
                                       bool& truncated, std::string& warnings) {
    std::vector<Document> documents;
    for (const auto& entry : CollectEntries(git, repository, oid, options, truncated)) {
        Document document;
        document.path = entry.path;
        document.blob_oid = entry.oid;
        document.size = entry.size;
        document.title = entry.name;
        try {
            const auto blob = git.GetBlob(repository, entry.oid);
            const auto decoded = platform::Base64Decode(blob.content_base64);
            if (!decoded || !ValidUtf8(*decoded)) {
                warnings += entry.path + ":not_utf8;";
            } else {
                document.body = PlainText(*decoded);
                const auto heading = FirstHeading(*decoded);
                if (!heading.empty()) document.title = heading;
            }
        } catch (const ApiError& error) {
            warnings += entry.path + ":" + error.code() + ";";
        }
        if (warnings.size() > kMaxWarningBytes) {
            warnings = Utf8Prefix(warnings, kMaxWarningBytes);
        }
        documents.push_back(std::move(document));
    }
    return documents;
}

}

KnowledgeIndex::KnowledgeIndex(platform::Database& database, repository::GitService& git)
    : database_(database), git_(git) {}

void KnowledgeIndex::Configure(const Options& options) {
    Options next = options;
    while (!next.root.empty() && next.root.front() == '/') next.root.erase(next.root.begin());
    while (!next.root.empty() && next.root.back() == '/') next.root.pop_back();
    if (next.root.empty() || next.root.find("..") != std::string::npos ||
        next.root.find('\\') != std::string::npos) {
        throw ApiError(500, "INVALID_CONFIGURATION", "知识目录配置无效");
    }
    if (next.extensions.empty()) next.extensions = {"md"};
    for (auto& extension : next.extensions) {
        extension = Lower(extension);
        while (!extension.empty() && extension.front() == '.') extension.erase(extension.begin());
    }
    options_ = std::move(next);
}

bool KnowledgeIndex::Includes(const std::string& path) const { return knowledge::Includes(options_, path); }

std::optional<KnowledgeIndex::StoredState> KnowledgeIndex::ReadState(const std::string& repository_id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<StoredState> {
        platform::Statement query(database,
            "SELECT indexed_oid,root,page_count,status,last_error,updated_at FROM kb_index_state "
            "WHERE repository_id=?");
        query.Bind(1, repository_id);
        if (!query.Step()) return std::nullopt;
        StoredState state;
        state.indexed_oid = query.Text(0);
        state.root = query.Text(1);
        state.page_count = query.Int64(2);
        state.status = query.Text(3);
        state.last_error = query.Text(4);
        state.updated_at = query.Int64(5);
        return state;
    });
}

void KnowledgeIndex::RecordError(const std::string& repository_id, const std::string& message) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "INSERT INTO kb_index_state(repository_id,indexed_oid,root,page_count,status,last_error,updated_at) "
            "VALUES(?,'',?,0,'error',?,?) ON CONFLICT(repository_id) DO UPDATE SET "
            "status='error',last_error=excluded.last_error,updated_at=excluded.updated_at");
        update.Bind(1, repository_id);
        update.Bind(2, options_.root);
        update.Bind(3, Utf8Prefix(message, kMaxWarningBytes));
        update.Bind(4, platform::NowMs());
        update.Step();
    });
}

void KnowledgeIndex::Refresh(const Repository& repository) {
    std::lock_guard<std::mutex> guard(refresh_mutex_);
    std::optional<std::string> oid;
    try {
        oid = git_.DefaultBranchOid(repository);
    } catch (const ApiError& error) {
        RecordError(repository.id, error.code());
        return;
    }
    const auto stored = ReadState(repository.id);
    if (stored && stored->status == "ready" && stored->root == options_.root &&
        stored->indexed_oid == oid.value_or("")) {
        return;
    }
    bool truncated{};
    std::string warnings;
    std::vector<Document> documents;
    if (oid) {
        try {
            documents = CollectDocuments(git_, repository, *oid, options_, truncated, warnings);
        } catch (const ApiError& error) {
            RecordError(repository.id, error.code());
            return;
        }
    }
    if (truncated) warnings += "truncated;";
    try {
        // The default branch may have moved while Git objects were being read.
        // Never let an older generation overwrite a newer one.
        if (git_.DefaultBranchOid(repository) != oid) return;
    } catch (const ApiError&) {
        return;
    }
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* database) {
            {
                platform::Statement clear(database, "DELETE FROM kb_search WHERE repository_id=?");
                clear.Bind(1, repository.id);
                clear.Step();
            }
            {
                platform::Statement clear(database, "DELETE FROM kb_documents WHERE repository_id=?");
                clear.Bind(1, repository.id);
                clear.Step();
            }
            for (const auto& document : documents) {
                platform::Statement insert(database,
                    "INSERT INTO kb_documents(repository_id,path,title,blob_oid,size) VALUES(?,?,?,?,?)");
                insert.Bind(1, repository.id);
                insert.Bind(2, document.path);
                insert.Bind(3, document.title);
                insert.Bind(4, document.blob_oid);
                insert.Bind(5, document.size);
                insert.Step();
                platform::Statement indexed(database,
                    "INSERT INTO kb_search(repository_id,path,title,body) VALUES(?,?,?,?)");
                indexed.Bind(1, repository.id);
                indexed.Bind(2, document.path);
                indexed.Bind(3, document.title);
                indexed.Bind(4, document.body);
                indexed.Step();
            }
            platform::Statement state(database,
                "INSERT INTO kb_index_state(repository_id,indexed_oid,root,page_count,status,last_error,updated_at) "
                "VALUES(?,?,?,?,?,?,?) ON CONFLICT(repository_id) DO UPDATE SET "
                "indexed_oid=excluded.indexed_oid,root=excluded.root,page_count=excluded.page_count,"
                "status=excluded.status,last_error=excluded.last_error,updated_at=excluded.updated_at");
            state.Bind(1, repository.id);
            state.Bind(2, oid.value_or(""));
            state.Bind(3, options_.root);
            state.Bind(4, static_cast<std::int64_t>(documents.size()));
            state.Bind(5, oid ? "ready" : "empty");
            state.Bind(6, Utf8Prefix(warnings, kMaxWarningBytes));
            state.Bind(7, platform::NowMs());
            state.Step();
        });
    });
}

KnowledgeTree KnowledgeIndex::Tree(const Repository& repository, const std::optional<std::string>& ref) {
    KnowledgeTree tree;
    tree.root = options_.root;
    tree.ref = (ref && !ref->empty()) ? *ref : "refs/heads/" + repository.default_branch;
    const auto oid = git_.ResolveCommit(repository, ref);
    tree.resolved_oid = oid;
    if (!oid) return tree;
    for (const auto& entry : CollectEntries(git_, repository, *oid, options_, tree.truncated)) {
        tree.items.push_back(KnowledgeItem{entry.path, entry.name, "page", entry.size});
    }
    return tree;
}

KnowledgePage KnowledgeIndex::Page(const Repository& repository, const std::optional<std::string>& ref,
                                   const std::optional<std::string>& oid, const std::string& path) {
    if (!Includes(path)) {
        throw ApiError(400, "INVALID_PATH", "路径不在知识目录内或扩展名不受支持");
    }
    const auto source = oid ? oid : git_.ResolveCommit(repository, ref);
    if (!source) throw ApiError(404, "NOT_FOUND", "Knowledge page not found");
    TreeListing listing;
    try {
        listing = git_.GetTree(repository, *source, DirectoryOf(path));
    } catch (const ApiError& error) {
        if (error.status() == 404) throw ApiError(404, "NOT_FOUND", "Knowledge page not found");
        throw;
    }
    const auto name = NameOf(path);
    for (const auto& entry : listing.items) {
        if (entry.name != name || entry.type != "blob") continue;
        const auto blob = git_.GetBlob(repository, entry.oid);
        const auto decoded = platform::Base64Decode(blob.content_base64);
        if (!decoded || !ValidUtf8(*decoded)) {
            throw ApiError(400, "INVALID_ARGUMENT", "知识页不是有效的 UTF-8 文本");
        }
        KnowledgePage page;
        page.ref = oid ? *oid : ((ref && !ref->empty()) ? *ref : "refs/heads/" + repository.default_branch);
        page.source_oid = *source;
        page.path = path;
        page.blob_oid = entry.oid;
        page.size = blob.size;
        page.content = std::move(*decoded);
        page.title = FirstHeading(page.content);
        if (page.title.empty()) page.title = name;
        return page;
    }
    throw ApiError(404, "NOT_FOUND", "Knowledge page not found");
}

KnowledgeStatus KnowledgeIndex::Status(const Repository& repository) {
    KnowledgeStatus status;
    status.root = options_.root;
    const auto stored = ReadState(repository.id);
    status.current_oid = git_.DefaultBranchOid(repository);
    if (!stored) {
        status.status = "empty";
        return status;
    }
    if (!stored->indexed_oid.empty()) status.indexed_oid = stored->indexed_oid;
    status.page_count = stored->page_count;
    status.indexed_at = stored->updated_at;
    status.last_error = stored->last_error;
    if (stored->status == "error") {
        status.status = "error";
    } else if (!status.indexed_oid) {
        status.status = "empty";
    } else if (!status.current_oid || *status.current_oid != *status.indexed_oid) {
        status.status = "stale";
    } else {
        status.status = "ready";
    }
    return status;
}

KnowledgeSearch KnowledgeIndex::Search(const Repository& repository, const std::string& query, int limit) {
    KnowledgeSearch result;
    result.query = query;
    const auto status = Status(repository);
    result.status = status.status;
    result.indexed_oid = status.indexed_oid;
    if (!status.indexed_oid) return result;
    const bool trigram = Codepoints(query) >= 3;
    database_.WithConnection([&](sqlite3* database) {
        if (trigram) {
            platform::Statement search(database,
                "SELECT path,title,body,-bm25(kb_search) FROM kb_search "
                "WHERE kb_search MATCH ? AND repository_id=? ORDER BY bm25(kb_search),path LIMIT ?");
            search.Bind(1, EscapeFts(query));
            search.Bind(2, repository.id);
            search.Bind(3, static_cast<std::int64_t>(limit));
            while (search.Step()) {
                KnowledgeHit hit;
                hit.path = search.Text(0);
                hit.title = search.Text(1);
                hit.snippet = Snippet(search.Text(2), query);
                hit.score = search.Real(3);
                hit.source_oid = *status.indexed_oid;
                result.hits.push_back(std::move(hit));
            }
        } else {
            const auto pattern = "%" + EscapeLike(query) + "%";
            platform::Statement search(database,
                "SELECT path,title,body FROM kb_search WHERE repository_id=? AND "
                "(title LIKE ? ESCAPE '\\' OR body LIKE ? ESCAPE '\\') ORDER BY path LIMIT 201");
            search.Bind(1, repository.id);
            search.Bind(2, pattern);
            search.Bind(3, pattern);
            std::size_t rows{};
            while (search.Step()) {
                ++rows;
                if (rows > static_cast<std::size_t>(limit)) {
                    throw ApiError(400, "QUERY_TOO_BROAD", "关键词过短且命中过多，请加长关键词");
                }
                KnowledgeHit hit;
                hit.path = search.Text(0);
                hit.title = search.Text(1);
                hit.snippet = Snippet(search.Text(2), query);
                hit.score = 0.0;
                hit.source_oid = *status.indexed_oid;
                result.hits.push_back(std::move(hit));
            }
        }
    });
    return result;
}

GlobalKnowledgeSearch KnowledgeIndex::SearchAcrossRepositories(
    const std::vector<Repository>& repositories, const std::string& query, int limit) {
    GlobalKnowledgeSearch result;
    result.query = query;
    result.limit = limit;
    const bool trigram = Codepoints(query) >= 3;
    const auto pattern = trigram ? EscapeFts(query) : "%" + EscapeLike(query) + "%";
    const auto before = [](const GlobalKnowledgeHit& left, const GlobalKnowledgeHit& right) {
        if (left.score != right.score) return left.score > right.score;
        if (left.repository_id != right.repository_id) return left.repository_id < right.repository_id;
        return left.path < right.path;
    };
    database_.WithConnection([&](sqlite3* database) {
        // bm25 uses the same shared FTS corpus for every repository. Each repository's
        // top limit is sufficient for the global top limit; merge with bounded memory.
        // Separate bound queries avoid SQLite's parameter-count limit for large ACLs.
        for (const auto& repository : repositories) {
            const std::string select =
                "SELECT kb_search.path,kb_search.title,kb_search.body," +
                std::string(trigram ? "-bm25(kb_search)" : "0.0") + ",s.indexed_oid,d.blob_oid "
                "FROM kb_search JOIN kb_index_state s ON s.repository_id=kb_search.repository_id "
                "JOIN kb_documents d ON d.repository_id=kb_search.repository_id AND d.path=kb_search.path "
                "WHERE kb_search.repository_id=? AND s.indexed_oid!='' AND ";
            platform::Statement search(database, select + (trigram
                ? "kb_search MATCH ? ORDER BY bm25(kb_search),kb_search.path LIMIT ?"
                : "(kb_search.title LIKE ? ESCAPE '\\' OR kb_search.body LIKE ? ESCAPE '\\') "
                  "ORDER BY kb_search.path LIMIT ?"));
            search.Bind(1, repository.id);
            search.Bind(2, pattern);
            if (!trigram) search.Bind(3, pattern);
            search.Bind(trigram ? 3 : 4, static_cast<std::int64_t>(limit + (trigram ? 0 : 1)));
            while (search.Step()) {
                GlobalKnowledgeHit hit;
                hit.path = search.Text(0);
                hit.title = search.Text(1);
                hit.snippet = Snippet(search.Text(2), query);
                hit.score = search.Real(3);
                hit.source_oid = search.Text(4);
                hit.blob_oid = search.Text(5);
                hit.repository_id = repository.id;
                hit.project_id = repository.project_id;
                hit.repository_slug = repository.slug;
                hit.repository_name = repository.name;
                result.hits.push_back(std::move(hit));
                // Only authorized matches contribute to this guard, across all repositories.
                if (!trigram && result.hits.size() > static_cast<std::size_t>(limit)) {
                    throw ApiError(400, "QUERY_TOO_BROAD", "关键词过短且命中过多，请加长关键词");
                }
            }
            std::sort(result.hits.begin(), result.hits.end(), before);
            if (result.hits.size() > static_cast<std::size_t>(limit)) result.hits.resize(limit);
        }
    });
    return result;
}

void KnowledgeIndex::Purge(const std::string& repository_id) {
    database_.WithConnection([&](sqlite3* database) {
        for (const char* statement : {"DELETE FROM kb_search WHERE repository_id=?",
                                      "DELETE FROM kb_documents WHERE repository_id=?",
                                      "DELETE FROM kb_index_state WHERE repository_id=?"}) {
            platform::Statement clear(database, statement);
            clear.Bind(1, repository_id);
            clear.Step();
        }
    });
}

}
