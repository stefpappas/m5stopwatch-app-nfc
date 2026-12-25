/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "notes_ap.h"

#include <dns_server.h>
#include <esp_err.h>
#include <esp_event.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <lwip/ip_addr.h>
#include <nvs_flash.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <hal/hal.h>
#include <mooncake_log.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace nfc_notes {
namespace {

constexpr const char* kTag = "NFC-Notes";
constexpr const char* kJsonType = "application/json";

constexpr const char* kNotesHtml = R"NFCHTML(<!doctype html>
<html><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>NFC Notes</title>
<style>
body{margin:0;background:#05070c;color:#e6edf5;font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
header{padding:20px 16px 4px;display:flex;align-items:center;justify-content:space-between}
h1{font-size:22px;margin:0}
button,a{font:inherit}
.btn{display:inline-block;padding:10px 16px;border-radius:12px;border:1px solid #2a3b4c;background:#11263a;color:#e6edf5;text-decoration:none;cursor:pointer}
.btn.primary{border-color:#38bdf8;background:#123044}
.btn.del{border-color:#fb7185;background:#341a20;color:#fecdd3}
#status{padding:0 16px 8px;color:#7c8ea3;font-size:12px}
#list{padding:4px 16px 12px;display:grid;gap:12px;align-content:start}
.card{background:#0d1524;border:1px solid #1a2940;border-radius:16px;padding:14px}
.name{font-weight:600;word-break:break-all}
.meta{color:#7c8ea3;font-size:13px;margin:4px 0 12px}
.row{display:flex;gap:10px}
.empty{color:#7c8ea3;padding:24px 16px}
.foot{color:#7c8ea3;font-size:12px;padding:0 16px 28px}
</style></head>
<body>
<header><h1>NFC Notes</h1><button class="btn" onclick="load(true)">Refresh</button></header>
<div id="status">connecting...</div>
<div id="list" class="empty">Loading...</div>
<div class="foot">Text notes saved from the StopWatch NFC app. This page updates itself automatically. Wi-Fi turns off when you leave the app on the watch.</div>
<script>
var lastText = null;
var busy = false;
function render(text){
  var el = document.getElementById('list');
  var notes = [];
  try { notes = JSON.parse(text); } catch(e) { notes = []; }
  if (!notes.length) { el.className='empty'; el.textContent='No notes yet. Scan a card on the watch.'; return; }
  el.className='';
  el.innerHTML = notes.map(function(n){
    var nm = n.name.replace(/[^A-Za-z0-9_.]/g, '');
    return '<div class="card"><div class="name">' + nm + '</div>' +
      '<div class="meta">' + n.size + ' bytes &middot; ' + n.date + '</div>' +
      '<div class="row"><a class="btn primary" href="/note?name=' + encodeURIComponent(nm) + '">Download</a>' +
      '<button class="btn del" onclick="delNote(\'' + nm + '\')">Delete</button></div></div>';
  }).join('');
}
async function load(force){
  if (busy && !force) return;
  busy = true;
  var st = document.getElementById('status');
  try {
    var ctl = new AbortController();
    var tid = setTimeout(function(){ ctl.abort(); }, 2500);
    var r = await fetch('/notes', {cache:'no-store', signal: ctl.signal});
    clearTimeout(tid);
    var text = await r.text();
    if (text !== lastText) { lastText = text; render(text); }
    st.textContent = 'auto refresh on - ' + new Date().toLocaleTimeString();
  } catch(e) {
    st.textContent = 'waiting for watch...';
  }
  busy = false;
}
async function delNote(name){
  if (!confirm('Delete ' + name + '?')) return;
  try { await fetch('/note?name=' + encodeURIComponent(name), {method:'DELETE'}); } catch(e) {}
  lastText = null;
  load(true);
}
load(true);
setInterval(function(){ load(false); }, 1200);
</script>
</body></html>
)NFCHTML";

std::atomic<bool> g_stop{false};
TaskHandle_t volatile g_task = nullptr;
EventGroupHandle_t g_done_ev = nullptr;

httpd_handle_t g_server = nullptr;
std::unique_ptr<DnsServer> g_dns;
esp_netif_t* g_ap_netif = nullptr;

// Cached /notes JSON (rebuilt only after a save or delete) so polling is instant.
std::mutex g_list_mutex;
std::string g_list_json;
bool g_list_dirty = true;

void invalidate_note_list()
{
    std::lock_guard<std::mutex> lock(g_list_mutex);
    g_list_dirty = true;
}

bool ensure_wifi_stack_ready()
{
    static bool initialized = false;
    if (initialized) return true;

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) return false;

    ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return false;

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return false;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable         = false;
    ret                    = esp_wifi_init(&cfg);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return false;

    initialized = true;
    return true;
}

bool valid_note_name(const char* name)
{
    if (name == nullptr) return false;
    const size_t len = std::strlen(name);
    if (len < 9 || len >= 48) return false;
    if (std::strncmp(name, "nfc_", 4) != 0) return false;
    if (std::strcmp(name + len - 4, ".txt") != 0) return false;
    for (size_t i = 4; i < len - 4; ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (!std::isalnum(c) && c != '_') return false;
    }
    return true;
}

// GET/DELETE /note?name=nfc_XXXX.txt
bool get_name_param(httpd_req_t* req, char* out, size_t cap)
{
    char query[96] = {};
    if (httpd_req_get_url_query_len(req) <= 0) return false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return false;
    if (httpd_query_key_value(query, "name", out, cap) != ESP_OK) return false;
    return valid_note_name(out);
}

std::string note_path(const char* name)
{
    return std::string(kDir) + "/" + name;
}

void json_escape_append(std::string& out, const char* s)
{
    for (const char* p = s; *p != '\0'; ++p) {
        if (*p == '"' || *p == '\\') {
            out += '\\';
            out += *p;
        } else if (static_cast<unsigned char>(*p) < 0x20) {
            out += ' ';
        } else {
            out += *p;
        }
    }
}

esp_err_t handle_index(httpd_req_t* req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, kNotesHtml, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

std::string build_notes_json()
{
    std::vector<std::string> names;
    DIR* dir = opendir(kDir);
    if (dir != nullptr) {
        while (struct dirent* ent = readdir(dir)) {
            if (valid_note_name(ent->d_name)) names.emplace_back(ent->d_name);
        }
        closedir(dir);
    }

    std::string json = "[";
    bool first       = true;
    for (const auto& name : names) {
        struct stat st = {};
        if (stat(note_path(name.c_str()).c_str(), &st) != 0) continue;
        char date[32] = {};
        struct tm tmv = {};
        localtime_r(&st.st_mtime, &tmv);
        std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &tmv);
        if (!first) json += ',';
        first = false;
        json += "{\"name\":\"";
        json_escape_append(json, name.c_str());
        json += "\",\"size\":";
        json += std::to_string(static_cast<long long>(st.st_size));
        json += ",\"date\":\"";
        json += date;
        json += "\"}";
    }
    json += "]";
    return json;
}

esp_err_t handle_list(httpd_req_t* req)
{
    std::string json;
    {
        std::lock_guard<std::mutex> lock(g_list_mutex);
        if (g_list_dirty) {
            g_list_json  = build_notes_json();
            g_list_dirty = false;
        }
        json = g_list_json;
    }
    httpd_resp_set_type(req, kJsonType);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json.c_str(), json.size());
    return ESP_OK;
}

esp_err_t handle_get_note(httpd_req_t* req)
{
    char name[64] = {};
    if (!get_name_param(req, name, sizeof(name))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad note name");
        return ESP_FAIL;
    }
    const std::string path = note_path(name);
    FILE* f                = std::fopen(path.c_str(), "rb");
    if (f == nullptr) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "note not found");
        return ESP_FAIL;
    }
    std::string body;
    char buf[512];
    while (true) {
        const size_t n = std::fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        body.append(buf, n);
    }
    std::fclose(f);

    char disp[96];
    std::snprintf(disp, sizeof(disp), "attachment; filename=\"%s\"", name);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, body.c_str(), body.size());
    return ESP_OK;
}

esp_err_t handle_delete_note(httpd_req_t* req)
{
    char name[64] = {};
    if (!get_name_param(req, name, sizeof(name))) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad note name");
        return ESP_FAIL;
    }
    const std::string path = note_path(name);
    const bool ok          = unlink(path.c_str()) == 0;
    if (!ok) {
        mclog::tagWarn(kTag, "delete failed {} errno={}", path, errno);
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "note not found");
        return ESP_FAIL;
    }
    mclog::tagInfo(kTag, "deleted {}", name);
    invalidate_note_list();
    httpd_resp_set_type(req, kJsonType);
    httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t handle_captive(httpd_req_t* req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", kApUrl);
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, nullptr, 0);
    return ESP_OK;
}

bool start_web_server()
{
    httpd_config_t config           = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers         = 12;
    config.stack_size               = 6144;
    config.lru_purge_enable         = true;
    config.keep_alive_enable        = true;
    config.keep_alive_idle          = 6;
    config.keep_alive_interval      = 1;
    config.keep_alive_count         = 3;
    config.recv_wait_timeout        = 3;
    config.send_wait_timeout        = 3;
    config.uri_match_fn             = httpd_uri_match_wildcard;

    if (httpd_start(&g_server, &config) != ESP_OK) {
        g_server = nullptr;
        return false;
    }

    const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = handle_index, .user_ctx = nullptr},
        {.uri = "/notes", .method = HTTP_GET, .handler = handle_list, .user_ctx = nullptr},
        {.uri = "/note", .method = HTTP_GET, .handler = handle_get_note, .user_ctx = nullptr},
        {.uri = "/note", .method = HTTP_DELETE, .handler = handle_delete_note, .user_ctx = nullptr},
        {.uri = "/*", .method = HTTP_GET, .handler = handle_captive, .user_ctx = nullptr},
    };
    for (const auto& r : routes) {
        if (httpd_register_uri_handler(g_server, &r) != ESP_OK) {
            mclog::tagError(kTag, "register route {} failed", r.uri);
            return false;
        }
    }
    return true;
}

bool ap_start()
{
    if (!ensure_wifi_stack_ready()) {
        mclog::tagError(kTag, "wifi stack init failed");
        return false;
    }

    if (g_ap_netif == nullptr) {
        g_ap_netif = esp_netif_create_default_wifi_ap();
    }
    if (g_ap_netif == nullptr) {
        mclog::tagError(kTag, "AP netif failed");
        return false;
    }

    esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    esp_netif_dhcps_stop(g_ap_netif);
    esp_netif_set_ip_info(g_ap_netif, &ip_info);
    esp_netif_dhcps_start(g_ap_netif);

    g_dns = std::make_unique<DnsServer>();
    g_dns->Start(ip_info.gw);

    wifi_config_t wifi_config = {};
    std::strncpy(reinterpret_cast<char*>(wifi_config.ap.ssid), kApSsid,
                 sizeof(wifi_config.ap.ssid) - 1);
    wifi_config.ap.ssid_len       = uint8_t(std::strlen(kApSsid));
    wifi_config.ap.channel        = 1;
    wifi_config.ap.max_connection = 4;
    wifi_config.ap.authmode       = WIFI_AUTH_OPEN;
    wifi_config.ap.pmf_cfg.required = false;

    esp_err_t ret = esp_wifi_stop();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_NOT_STARTED && ret != ESP_ERR_WIFI_MODE) {
        ESP_LOGW(kTag, "wifi stop before ap failed: %s", esp_err_to_name(ret));
    }
    if (esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK ||
        esp_wifi_set_config(WIFI_IF_AP, &wifi_config) != ESP_OK ||
        esp_wifi_set_ps(WIFI_PS_NONE) != ESP_OK || esp_wifi_start() != ESP_OK) {
        mclog::tagError(kTag, "failed to start AP");
        return false;
    }
    if (!start_web_server()) {
        mclog::tagError(kTag, "web server failed");
        return false;
    }
    mclog::tagInfo(kTag, "AP {} up at {}", kApSsid, kApUrl);
    return true;
}

void ap_stop()
{
    if (g_server != nullptr) {
        httpd_stop(g_server);
        g_server = nullptr;
    }
    if (g_dns) {
        g_dns->Stop();
        g_dns.reset();
    }
    const esp_err_t ret = esp_wifi_stop();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_NOT_STARTED && ret != ESP_ERR_WIFI_MODE) {
        ESP_LOGW(kTag, "wifi stop failed: %s", esp_err_to_name(ret));
    }
    if (g_ap_netif != nullptr) {
        esp_netif_destroy_default_wifi(g_ap_netif);
        g_ap_netif = nullptr;
    }
    mclog::tagInfo(kTag, "AP stopped");
}

void ap_task(void*)
{
    if (ap_start()) {
        while (!g_stop.load()) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        ap_stop();
    }
    GetHAL().endExclusiveAp();
    g_task = nullptr;
    if (g_done_ev != nullptr) {
        xEventGroupSetBits(g_done_ev, BIT0);
    }
    vTaskDelete(nullptr);
}

}  // namespace

bool save_text(const char* file_name, const std::string& text)
{
    if (!valid_note_name(file_name)) {
        mclog::tagError(kTag, "bad note name {}", file_name ? file_name : "null");
        return false;
    }
    if (mkdir(kDir, 0775) != 0 && errno != EEXIST) {
        mclog::tagError(kTag, "mkdir {} failed errno={}", kDir, errno);
        return false;
    }
    const std::string path = note_path(file_name);
    FILE* f                = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        mclog::tagError(kTag, "open {} failed errno={}", path, errno);
        return false;
    }
    const size_t written = std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    if (written != text.size()) {
        mclog::tagError(kTag, "write {} incomplete {}/{}", path, written, text.size());
        return false;
    }
    mclog::tagInfo(kTag, "saved {} ({} bytes)", path, text.size());
    invalidate_note_list();
    return true;
}

bool start()
{
    if (g_task != nullptr) return true;

    if (g_done_ev == nullptr) {
        g_done_ev = xEventGroupCreate();
        if (g_done_ev == nullptr) return false;
    }
    g_stop.store(false);

    GetHAL().beginExclusiveAp();

    TaskHandle_t handle = nullptr;
    if (xTaskCreate(&ap_task, "nfc_notes_ap", 8192, nullptr, 2, &handle) != pdPASS) {
        g_task = nullptr;
        GetHAL().endExclusiveAp();
        mclog::tagError(kTag, "task create failed");
        return false;
    }
    g_task = handle;
    return true;
}

void stop()
{
    if (g_task == nullptr) return;
    g_stop.store(true);
    if (g_done_ev != nullptr) {
        xEventGroupWaitBits(g_done_ev, BIT0, pdTRUE, pdTRUE, pdMS_TO_TICKS(2500));
    }
}

bool running()
{
    return g_task != nullptr;
}

}  // namespace nfc_notes
