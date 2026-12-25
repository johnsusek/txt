#include "platform/platform.hpp"
#include "run/run.hpp"
#include "spec/spec.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iostream>
#include <sstream>

using nlohmann::json;

static const std::string modern = "2026-07-28";
static const std::vector<std::string> legacy = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
static const std::string versionField = "io.modelcontextprotocol/protocolVersion";
static const json serverInfo = {{"name", "txt"}, {"version", "0.2.0"}};
static const json capabilities = {{"tools", json::object()}};

static const json tool = {
  {"name", "tool"},
  {"title", "Text editor"},
  {"description", usage},
  {"inputSchema", {
    {"type", "object"},
    {"properties", {
      {"spec", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Blocks, each an @@ header with the lines it takes under it, and no line break after its last line. A swap's @@ with goes in the swap's block."}}},
      {"key", {{"type", "string"}, {"description", "The key an earlier read or find printed. Pass it on every later call, and never hand it to another agent, which gets its own."}}}
    }},
    {"required", json::array({"spec"})}
  }},
  {"annotations", {{"destructiveHint", true}, {"openWorldHint", false}}}
};

static const json none;

// What an object holds under a name, or null if it holds nothing there or is no object.
static const json& member(const json& object, const std::string& name) {
  if (!object.is_object()) return none;

  auto found = object.find(name);
  return found == object.end() ? none : *found;
}

static std::string text(const json& object, const std::string& name) {
  const json& value = member(object, name);
  return value.is_string() ? value.get<std::string>() : "";
}

static json failure(int code, const std::string& message) {
  return {{"error", {{"code", code}, {"message", message}}}};
}

// A spec that fails is still a result, marked as an error, so the model reads what went wrong and can try again.
static json callTool(const json& arguments, Keys& keys) {
  std::ostringstream output;
  bool succeeded = false;
  const json& spec = member(arguments, "spec");
  const json& key = member(arguments, "key");
  bool strings = spec.is_array() && std::all_of(spec.begin(), spec.end(), [](const json& block) { return block.is_string(); });

  if (strings && (key.is_null() || key.is_string())) {
    // Nothing a spec throws may end the server, since every key's record of read lines would go with it.
    try {
      succeeded = runSpec(spec.get<std::vector<std::string>>(), text(arguments, "key"), keys, output);
    } catch (const std::exception& failure) {
      output << "txt failed: " << failure.what() << "\n";
    }
  } else {
    output << "spec has to be a list of strings, and key a string if there is one\n";
  }

  std::string said = std::move(output).str();

  if (said.empty()) said = "ok\n";

  said.pop_back();
  json content = {{"type", "text"}, {"text", std::move(said)}};
  json result = {{"content", json::array()}, {"isError", !succeeded}};
  result["content"].push_back(std::move(content));
  return result;
}

// The reply to one request, holding either its result or its error.
static json answer(const json& request, Keys& keys) {
  std::string method = text(request, "method");
  const json& params = member(request, "params");
  const json& version = member(member(params, "_meta"), versionField);
  json result;
  json reply;

  // A request that names its protocol version is the stateless kind that 2026-07-28 brought in. One that names none belongs to an initialize handshake.
  if (!version.is_null() && version != modern) {
    reply = failure(-32022, "Unsupported protocol version");
    reply["error"]["data"] = {{"supported", json::array({modern})}, {"requested", version}};
    return reply;
  }

  if (method == "initialize") {
    std::string requested = text(params, "protocolVersion");
    bool known = std::find(legacy.begin(), legacy.end(), requested) != legacy.end();
    result = {{"protocolVersion", known ? requested : legacy[0]}, {"capabilities", capabilities}, {"serverInfo", serverInfo}, {"instructions", instructions}};
  } else if (method == "server/discover") {
    result = {{"supportedVersions", json::array({modern})}, {"capabilities", capabilities}, {"instructions", instructions}};
  } else if (method == "tools/list") {
    result = {{"tools", json::array({tool})}};
  } else if (method == "tools/call" && text(params, "name") == "tool") {
    result = callTool(member(params, "arguments"), keys);
  } else if (method == "tools/call") {
    return failure(-32602, "Unknown tool: " + text(params, "name"));
  } else if (method == "ping") {
    result = json::object();
  } else {
    return failure(-32601, "Method not found: " + method);
  }

  if (version.is_null() && method != "server/discover") {
    reply["result"] = std::move(result);
    return reply;
  }

  result["resultType"] = "complete";
  result["_meta"]["io.modelcontextprotocol/serverInfo"] = serverInfo;

  if (method == "server/discover" || method == "tools/list") {
    result["ttlMs"] = 3600000;
    result["cacheScope"] = "public";
  }

  reply["result"] = std::move(result);
  return reply;
}

int main() {
  Keys keys;
  std::string line;
  raiseFileLimit();

  while (std::getline(std::cin, line)) {
    if (blank(line)) continue;

    json request = json::parse(line, nullptr, false);
    json reply;

    if (request.is_discarded()) {
      reply = failure(-32700, "Parse error");
    } else if (!request.is_object()) {
      reply = failure(-32600, "Invalid Request");
    } else if (!request.contains("method") || !request.contains("id")) {
      // A notification or a response, and neither gets an answer.
      continue;
    } else {
      reply = answer(request, keys);
    }

    reply["jsonrpc"] = "2.0";
    reply["id"] = member(request, "id");
    std::cout << reply.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
  }

  return 0;
}
