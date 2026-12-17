#include "webserver.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "nvs.h"
#include "nvs_flash.h"

#include "cJSON.h"

#include "main.h"
#include "opensky_client.h"

static const char *TAG = "WEBSERVER";

#define OPENSKY_NAMESPACE "opensky"

static bool IsValidDataUrl(
    const char *url)
{
    if (!url ||
        strlen(url) < 8)
    {
        return false;
    }

    if (strncmp(url, "http://", 7) != 0 &&
        strncmp(url, "https://", 8) != 0)
    {
        return false;
    }

    /* Reject whitespace and control characters outright. */
    for (const char *p = url; *p; p++)
    {
        if (*p <= ' ' ||
            *p == '"' ||
            *p == '\\')
        {
            return false;
        }
    }

    return true;
}

/* Reads a small JSON request body into a NUL-terminated heap buffer. */
static char *ReadRequestBody(
    httpd_req_t *req,
    int maxLength)
{
    int totalLen = req->content_len;

    if (totalLen <= 0 ||
        totalLen > maxLength)
    {
        return NULL;
    }

    char *buffer = malloc(totalLen + 1);

    if (!buffer)
    {
        return NULL;
    }

    int received = 0;

    while (received < totalLen)
    {
        int ret = httpd_req_recv(
            req,
            buffer + received,
            totalLen - received);

        if (ret <= 0)
        {
            free(buffer);
            return NULL;
        }

        received += ret;
    }

    buffer[received] = '\0';

    return buffer;
}

static esp_err_t SetLocationHandler(
    httpd_req_t *req)
{
    char *body = ReadRequestBody(req, 256);

    if (!body)
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Invalid request");

        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(body);

    free(body);

    if (!root)
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Invalid JSON");

        return ESP_FAIL;
    }

    cJSON *latItem = cJSON_GetObjectItem(root, "lat");
    cJSON *lonItem = cJSON_GetObjectItem(root, "lon");
    cJSON *rangeItem = cJSON_GetObjectItem(root, "rangeKm");
    cJSON *cycleItem = cJSON_GetObjectItem(root, "cycleSeconds");
    cJSON *factItem = cJSON_GetObjectItem(root, "factSeconds");

    double lat =
        cJSON_IsNumber(latItem)
            ? latItem->valuedouble
            : NAN;

    double lon =
        cJSON_IsNumber(lonItem)
            ? lonItem->valuedouble
            : NAN;

    double range =
        cJSON_IsNumber(rangeItem)
            ? rangeItem->valuedouble
            : GetRadarRange();

    double cycle =
        cJSON_IsNumber(cycleItem)
            ? cycleItem->valuedouble
            : GetAircraftCycle();

    double fact =
        cJSON_IsNumber(factItem)
            ? factItem->valuedouble
            : GetFunFactSeconds();

    cJSON_Delete(root);

    if (!isfinite(lat) ||
        !isfinite(lon) ||
        lat < -90.0 ||
        lat > 90.0 ||
        lon < -180.0 ||
        lon > 180.0)
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Latitude must be -90..90 and longitude -180..180");

        return ESP_FAIL;
    }

    if (!isfinite(range) ||
        range < 5.0 ||
        range > 200.0)
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Range must be 5..200 km");

        return ESP_FAIL;
    }

    if (!isfinite(cycle) ||
        (cycle != 0.0 &&
         (cycle < 2.0 || cycle > 120.0)))
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Cycle must be 0 (off) or 2..120 seconds");

        return ESP_FAIL;
    }

    if (!isfinite(fact) ||
        fact < 3.0 ||
        fact > 120.0)
    {
        httpd_resp_send_err(
            req,
            HTTPD_400_BAD_REQUEST,
            "Fact interval must be 3..120 seconds");

        return ESP_FAIL;
    }

    SetRadarSettings(
        (float)lat,
        (float)lon,
        (float)range,
        GetRadarPoll(),
        (float)cycle);

    SetFunFactSeconds((float)fact);

    ESP_LOGI(
        TAG,
        "Settings: %.5f, %.5f, range %.1f km, cycle %.1f s, fact %.1f s",
        lat,
        lon,
        range,
        cycle,
        fact);

    httpd_resp_send(
        req,
        "Settings saved",
        HTTPD_RESP_USE_STRLEN);

    return ESP_OK;
}

static esp_err_t StatusHandler(
    httpd_req_t *req)
{
    char dataUrl[128];

    OpenSky_GetDataUrl(
        dataUrl,
        sizeof(dataUrl));

    char json[512];

    int len = snprintf(
        json,
        sizeof(json),
        "{\"lat\":%.5f,\"lon\":%.5f,\"rangeKm\":%.1f,"
        "\"pollSeconds\":%.1f,\"cycleSeconds\":%.1f,"
        "\"factSeconds\":%.1f,\"aircraft\":%d,"
        "\"internalHeap\":%u,\"dataUrl\":\"%s\"}",
        GetRadarLat(),
        GetRadarLon(),
        GetRadarRange(),
        GetRadarPoll(),
        GetAircraftCycle(),
        GetFunFactSeconds(),
        gAircraftCount,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        dataUrl);

    if (len < 0 ||
        len >= (int)sizeof(json))
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Status too long");

        return ESP_FAIL;
    }

    httpd_resp_set_type(
        req,
        "application/json");

    return httpd_resp_send(
        req,
        json,
        HTTPD_RESP_USE_STRLEN);
}

static esp_err_t SelectedHandler(
    httpd_req_t *req)
{
    char readout[256];

    GetSelectedAircraftReadout(
        readout,
        sizeof(readout));

    char json[320];

    int len = snprintf(
        json,
        sizeof(json),
        "{\"selected\":\"%s\"}",
        readout);

    if (len < 0 ||
        len >= (int)sizeof(json))
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Readout too long");

        return ESP_FAIL;
    }

    httpd_resp_set_type(
        req,
        "application/json");

    return httpd_resp_send(
        req,
        json,
        HTTPD_RESP_USE_STRLEN);
}

static esp_err_t SetDataHandler(
    httpd_req_t *req)
{
    int totalLen = req->content_len;

    if (totalLen <= 0 || totalLen > 512)
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Invalid request");

        return ESP_FAIL;
    }

    char *buffer = malloc(totalLen + 1);

    if (!buffer)
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Out of memory");

        return ESP_FAIL;
    }

    int received = 0;

    while (received < totalLen)
    {
        int ret = httpd_req_recv(
            req,
            buffer + received,
            totalLen - received);

        if (ret <= 0)
        {
            free(buffer);

            httpd_resp_send_err(
                req,
                HTTPD_500_INTERNAL_SERVER_ERROR,
                "Receive failed");

            return ESP_FAIL;
        }

        received += ret;
    }

    buffer[received] = '\0';

    cJSON *root = cJSON_Parse(buffer);

    free(buffer);

    if (!root)
    {
        httpd_resp_send(
            req,
            "Invalid JSON",
            HTTPD_RESP_USE_STRLEN);

        return ESP_FAIL;
    }

    cJSON *dataUrl =
        cJSON_GetObjectItem(
            root,
            "dataUrl");

    if (!cJSON_IsString(dataUrl))
    {
        cJSON_Delete(root);

        httpd_resp_send(
            req,
            "Missing dataUrl",
            HTTPD_RESP_USE_STRLEN);

        return ESP_FAIL;
    }

    char url[128];

    strncpy(
        url,
        dataUrl->valuestring,
        sizeof(url) - 1);

    url[sizeof(url) - 1] = '\0';

    ESP_LOGI(
        TAG,
        "Data source URL: '%s'",
        url);

    bool saved;

    if (strlen(url) == 0)
    {
        /* An empty field clears the data source and returns to direct OpenSky. */
        saved = OpenSky_SetDataUrl("");
    }
    else if (IsValidDataUrl(url))
    {
        saved = OpenSky_SetDataUrl(url);
    }
    else
    {
        saved = false;
    }

    cJSON_Delete(root);

    if (strlen(url) > 0 &&
        !saved)
    {
        httpd_resp_send(
            req,
            "Invalid URL: expected http:// or https://",
            HTTPD_RESP_USE_STRLEN);

        return ESP_FAIL;
    }

    httpd_resp_send(
        req,
        saved ? "Data source saved"
              : "Save failed",
        HTTPD_RESP_USE_STRLEN);

    return ESP_OK;
}

static bool SaveCredentials(
    const char *clientId,
    const char *clientSecret)
{
    nvs_handle_t handle;

    esp_err_t err =
        nvs_open(
            OPENSKY_NAMESPACE,
            NVS_READWRITE,
            &handle);

    ESP_LOGI(
        TAG,
        "nvs_open=%s",
        esp_err_to_name(err));

    if (err != ESP_OK)
    {
        return false;
    }

    err = nvs_set_str(
        handle,
        "client_id",
        clientId);

    ESP_LOGI(
        TAG,
        "nvs_set_str(client_id)=%s",
        esp_err_to_name(err));

    err = nvs_set_str(
        handle,
        "client_secret",
        clientSecret);

    ESP_LOGI(
        TAG,
        "nvs_set_str(client_secret)=%s",
        esp_err_to_name(err));

    err = nvs_commit(handle);

    ESP_LOGI(
        TAG,
        "nvs_commit=%s",
        esp_err_to_name(err));

    nvs_close(handle);

    return err == ESP_OK;
}

static esp_err_t UploadHandler(
    httpd_req_t *req)
{
    int totalLen = req->content_len;

    if (totalLen <= 0 || totalLen > 2048)
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Invalid file");

        return ESP_FAIL;
    }

    char *buffer = malloc(totalLen + 1);

    if (!buffer)
    {
        httpd_resp_send_err(
            req,
            HTTPD_500_INTERNAL_SERVER_ERROR,
            "Out of memory");

        return ESP_FAIL;
    }

    int received = 0;

    while (received < totalLen)
    {
        int ret = httpd_req_recv(
            req,
            buffer + received,
            totalLen - received);

        if (ret <= 0)
        {
            free(buffer);

            httpd_resp_send_err(
                req,
                HTTPD_500_INTERNAL_SERVER_ERROR,
                "Receive failed");

            return ESP_FAIL;
        }

        received += ret;
    }

    buffer[received] = '\0';

    ESP_LOGI(TAG, "Received:\n%s", buffer);

    cJSON *root = cJSON_Parse(buffer);

    free(buffer);

    if (!root)
    {
        httpd_resp_send(
            req,
            "Invalid JSON",
            HTTPD_RESP_USE_STRLEN);

        return ESP_FAIL;
    }

    cJSON *clientId =
        cJSON_GetObjectItem(
            root,
            "clientId");

    cJSON *clientSecret =
        cJSON_GetObjectItem(
            root,
            "clientSecret");

    if (!cJSON_IsString(clientId) ||
        !cJSON_IsString(clientSecret))
    {
        cJSON_Delete(root);

        httpd_resp_send(
            req,
            "Missing clientId/clientSecret",
            HTTPD_RESP_USE_STRLEN);

        return ESP_FAIL;
    }

    SaveCredentials(
        clientId->valuestring,
        clientSecret->valuestring);

    cJSON_Delete(root);

    httpd_resp_send(
        req,
        "Credentials Saved",
        HTTPD_RESP_USE_STRLEN);

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();

    return ESP_OK;
}

static esp_err_t RootHandler(
    httpd_req_t *req)
{
    static const char html[] =
        "<!DOCTYPE html>"
        "<html>"
        "<body>"
        "<h2>OpenSky Credentials</h2>"

        "<p>Select credentials.json</p>"

        "<form method='POST' "
        "action='/upload' "
        "enctype='application/octet-stream'>"

        "<input type='file' "
        "id='fileInput'>"

        "<button type='button' "
        "onclick='uploadFile()'>Upload</button>"

        "</form>"

        "<h2>Radar Data Source</h2>"

        "<p>URL of your merge server, e.g. http://192.168.1.50:8000/states/all.<br>"
        "Leave empty to fetch directly from OpenSky.</p>"

        "<input type='text' id='dataUrl' "
        "placeholder='http://192.168.1.50:8000/states/all' "
        "style='width:340px'>"

        "<button type='button' "
        "onclick='saveDataUrl()'>Save Data Source</button>"

        "<h2>Radar Location</h2>"

        "<p>Latitude, longitude, sweep range (5-200 km), auto-cycle "
        "(0 = off, 2-120 s) and fun-fact rotation (3-120 s). The device "
        "starts at 0,0 until this is set.</p>"

        "<input type='number' id='lat' step='0.0001' "
        "style='width:120px' placeholder='lat'>"

        "<input type='number' id='lon' step='0.0001' "
        "style='width:120px' placeholder='lon'>"

        "<input type='number' id='range' min='5' max='200' step='1' "
        "style='width:120px' placeholder='range km'>"

        "<input type='number' id='cycle' min='0' max='120' step='1' "
        "style='width:120px' placeholder='cycle s'>"

        "<input type='number' id='fact' min='3' max='120' step='1' "
        "style='width:120px' placeholder='fact s'>"

        "<button type='button' "
        "onclick='saveLocation()'>Save Settings</button>"

        "<h2>Status</h2>"

        "<pre id='status'>loading...</pre>"

        "<script>"
        "async function uploadFile(){"

        "const file="
        "document.getElementById('fileInput').files[0];"

        "if(!file){"
        "alert('Select a file');"
        "return;"
        "}"

        "const data=await file.text();"

        "const response=await fetch('/upload',{"
        "method:'POST',"
        "headers:{"
        "'Content-Type':'application/json'"
        "},"
        "body:data"
        "});"

        "alert(await response.text());"
        "}"

        "async function saveDataUrl(){"

        "const v="
        "document.getElementById('dataUrl').value.trim();"

        "const response=await fetch('/setdata',{"
        "method:'POST',"
        "headers:{"
        "'Content-Type':'application/json'"
        "},"
        "body:JSON.stringify({dataUrl:v})"
        "});"

        "alert(await response.text());"
        "}"

        "async function saveLocation(){"

        "const lat=parseFloat("
        "document.getElementById('lat').value);"

        "const lon=parseFloat("
        "document.getElementById('lon').value);"

        "const range=parseFloat("
        "document.getElementById('range').value);"

        "const cycle=parseFloat("
        "document.getElementById('cycle').value);"

        "const fact=parseFloat("
        "document.getElementById('fact').value);"

        "if(!isFinite(lat)||!isFinite(lon)||!isFinite(range)||"
        "!isFinite(cycle)||!isFinite(fact)){"
        "alert('Enter latitude, longitude, range, cycle and fact');"
        "return;"
        "}"

        "const response=await fetch('/setlocation',{"
        "method:'POST',"
        "headers:{"
        "'Content-Type':'application/json'"
        "},"
        "body:JSON.stringify({lat:lat,lon:lon,rangeKm:range,"
        "cycleSeconds:cycle,factSeconds:fact})"
        "});"

        "alert(await response.text());"
        "}"

        "async function loadStatus(){"

        "try{"
        "const r=await fetch('/status');"
        "const j=await r.json();"

        "document.getElementById('dataUrl').value="
        "j.dataUrl||'';"

        "document.getElementById('lat').value="
        "j.lat.toFixed(4);"

        "document.getElementById('lon').value="
        "j.lon.toFixed(4);"

        "document.getElementById('range').value="
        "j.rangeKm;"

        "document.getElementById('cycle').value="
        "j.cycleSeconds;"

        "document.getElementById('fact').value="
        "j.factSeconds;"

        "document.getElementById('status').textContent="
        "`Aircraft: ${j.aircraft}  Internal heap: ${j.internalHeap} B  "
        "Poll: ${j.pollSeconds}s  Fact: ${j.factSeconds}s`;"

        "try{"
        "const s=await (await fetch('/selected')).json();"
        "document.getElementById('status').textContent+="
        "'\\nSelected: '+s.selected;"
        "}catch(e){}"
        "}catch(e){"
        "document.getElementById('status').textContent="
        "'Status unavailable';"
        "}"
        "}"

        "window.addEventListener('load',loadStatus);"
        "</script>"

        "</body>"
        "</html>";

    httpd_resp_set_type(
        req,
        "text/html");

    return httpd_resp_send(
        req,
        html,
        HTTPD_RESP_USE_STRLEN);
}

esp_err_t StartWebServer(void)
{
    httpd_config_t config =
        HTTPD_DEFAULT_CONFIG();

    httpd_handle_t server = NULL;

    if (httpd_start(
            &server,
            &config) != ESP_OK)
    {
        return ESP_FAIL;
    }

    httpd_uri_t root_uri =
        {
            .uri = "/",
            .method = HTTP_GET,
            .handler = RootHandler,
            .user_ctx = NULL};

    httpd_uri_t upload_uri =
        {
            .uri = "/upload",
            .method = HTTP_POST,
            .handler = UploadHandler,
            .user_ctx = NULL};

    httpd_uri_t setdata_uri =
        {
            .uri = "/setdata",
            .method = HTTP_POST,
            .handler = SetDataHandler,
            .user_ctx = NULL};

    httpd_uri_t setlocation_uri =
        {
            .uri = "/setlocation",
            .method = HTTP_POST,
            .handler = SetLocationHandler,
            .user_ctx = NULL};

    httpd_uri_t status_uri =
        {
            .uri = "/status",
            .method = HTTP_GET,
            .handler = StatusHandler,
            .user_ctx = NULL};

    httpd_uri_t selected_uri =
        {
            .uri = "/selected",
            .method = HTTP_GET,
            .handler = SelectedHandler,
            .user_ctx = NULL};

    httpd_register_uri_handler(
        server,
        &root_uri);

    httpd_register_uri_handler(
        server,
        &upload_uri);

    httpd_register_uri_handler(
        server,
        &setdata_uri);

    httpd_register_uri_handler(
        server,
        &setlocation_uri);

    httpd_register_uri_handler(
        server,
        &status_uri);

    httpd_register_uri_handler(
        server,
        &selected_uri);

    ESP_LOGI(
        TAG,
        "Web server started");

    return ESP_OK;
}
