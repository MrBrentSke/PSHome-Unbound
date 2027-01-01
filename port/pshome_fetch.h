#pragma once
#include <string>
#include <vector>
#include <stdint.h>
/* Fetch-once-and-keep. Returns true with the file in `out`, from
 * <root>/OFFLINE/<host>/<path> or, the first time, from the content server. */
bool pshome_fetch(const std::string& root, const std::string& url, std::vector<uint8_t>& out);
/* True for a web page where a file was asked for: the old Sony names now lead to an
 * empty site that answers everything with "200" and a scrap of HTML. */
bool pshome_not_the_file(const std::string& url, const std::vector<uint8_t>& body);
