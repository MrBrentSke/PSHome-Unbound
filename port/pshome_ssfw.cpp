/*
 * pshome_ssfw.cpp -- the player's own profile service, inside the program.
 *
 * Home keeps clothes, apartment layouts, rewards and save data on a web
 * service (port 10443). Here those requests are answered from, and stored in,
 * <USRDIR>/OFFLINE/profile/. Nothing is sent anywhere.
 */
#include "pshome_fetch.h"
#include <algorithm>
#include <filesystem>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
namespace fs = std::filesystem;

static bool load(const fs::path& p, std::string& s)
{
    FILE* f = fopen(p.string().c_str(), "rb"); if (!f) return false;
    char b[4096]; size_t n; s.clear(); while ((n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f); return true;
}
static bool save(const fs::path& p, const uint8_t* d, size_t n)
{
    std::error_code ec; fs::create_directories(p.parent_path(), ec);
    const fs::path t = p.string() + ".tmp"; FILE* f = fopen(t.string().c_str(), "wb"); if (!f) return false;
    const bool ok = fwrite(d, 1, n, f) == n; fclose(f); fs::rename(t, p, ec); return ok && !ec;
}

/* Returns the HTTP status, 0 when the URL is not a profile URL. */
int pshome_ssfw(const std::string& root, const std::string& player, const std::string& method, const std::string& url,
                const uint8_t* in, size_t n, std::vector<uint8_t>& out)
{
    const size_t s = url.find("://"), h = s == std::string::npos ? s : url.find('/', s + 3);
    if (h == std::string::npos || url.compare(h - 6 > h ? 0 : h - 6, 6, ":10443") != 0) return 0;
    std::string path = url.substr(h, url.find('?', h) - h);
    auto has = [&](const char* x) { return path.find(x) != std::string::npos; };
    auto reply = [&](int code, const std::string& b) { out.assign(b.begin(), b.end()); return code; };
    if (path.find("..") != std::string::npos) return reply(400, "");
    for (unsigned char c : path) if (c < 32 || strchr("\\:*\"<>|", c)) return reply(400, "");
    static std::mutex mx; std::lock_guard<std::mutex> l(mx);

    if (has("/login/token/psn")) {
        /* Home copies exactly 36 characters: name padded to 16, version, 14 digits. */
        unsigned long long h = 1469598103934665603ull; for (unsigned char c : player) h = (h ^ c) * 1099511628211ull;
        char tail[24]; snprintf(tail, sizeof tail, "018600%014llx", h & 0xffffffffffffffull);
        const std::string id = player.substr(0, 16) + std::string(player.size() < 16 ? 16 - player.size() : 0, 'H') + tail;
        return reply(201, "{\"session\":[{\"@id\":\"00000000-0000-4000-8000-000000000001\",\"person\":{\"@id\":\"" + id + "\",\"logonCount\":\"1\"}}]}");
    }
    if (has("/morelife")) return reply(200, "{}");

    const fs::path file = fs::path(root) / "OFFLINE" / "profile" / (path.substr(1) + (path.back() == '/' ? "index.json" : ".json"));
    const std::string last = path.substr(path.rfind('/') + 1);
    std::string cur;
    if (method == "GET") {
        bool have = load(file, cur);
        /* A saved outfit's portrait: versions before 9 could store a single stray byte for it. */
        if (have && has("/SaveDataService/") && last.compare(0, 27, "00000000-00000000-00000020-") == 0 && cur.size() < 64) have = false;
        if (has("/LayoutService/")) return have ? reply(200, "[{\"" + last + "\":" + cur + "}]") : reply(404, "");
        if (have) return reply(200, cur);
        if (has("/AvatarLayoutService/") && last == "list") {   /* the numbers of the saved outfits */
            std::string l; std::error_code ec; std::vector<int> v;
            for (auto& d : fs::directory_iterator(file.parent_path(), ec)) {
                const std::string t = d.path().stem().string();
                if (d.path().extension() == ".json" && !t.empty() && t.size() < 6 && t.find_first_not_of("0123456789") == std::string::npos) v.push_back(atoi(t.c_str()));
            }
            std::sort(v.begin(), v.end());
            for (int i : v) l += (l.empty() ? "" : ",") + std::to_string(i);
            return reply(200, "[" + l + "]");
        }
        if (has("/trunks/")) return reply(200, "{\"objects\":[]}");
        if (has("/RewardsService/") && has("counts")) return reply(200, "{ \"00000000-00000000-00000000-00000001\": 1 }");
        if (has("/RewardsService/") || (has("/AvatarLayoutService/") && has("/list"))) return reply(200, "[]");
        return reply(404, "");
    }
    if (method == "POST" || method == "PUT") { if (!save(file, in, n)) return reply(500, ""); return reply(200, "{}"); }
    if (method == "DELETE") { std::error_code ec; fs::remove(file, ec); return reply(200, ""); }
    return reply(405, "");
}
