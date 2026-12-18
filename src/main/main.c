#include "waveshare_rgb_lcd_port.h"
#include "ui.h"
#include "driver/gpio.h"

#include "driver/i2c.h"
#include <stdio.h>

#include "bm8563_min.h"

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include <math.h>
#include <time.h>

#include "esp_sntp.h"

#include "esp_http_client.h"
#include "opensky_client.h"
#include "webserver.h"
#include "radar.h"

#define MAX_WIFI_NETWORKS 30
#define DEFAULT_SCAN_LIST_SIZE 30

#define WIFI_NAMESPACE "wifi"
#define RADAR_NAMESPACE "radar"

static float radarLat = 13.1993f;
static float radarLon = 77.7067f;
static float radarRangeKm = 100.0f;
static float radarPollSeconds = 25.0f;
static float aircraftCycleSeconds = 0.0f;
static float funFactSeconds = 18.0f;
static lv_timer_t *funFactTimer = NULL;
static uint32_t lastAircraftCycleMs = 0;

// #define I2C_MASTER_NUM              I2C_NUM_0
#define I2C_MASTER_SDA_IO 15
#define I2C_MASTER_SCL_IO 16
// #define I2C_MASTER_FREQ_HZ         100000
#define I2C_MASTER_TX_BUF_DISABLE 0
#define I2C_MASTER_RX_BUF_DISABLE 0

#define DEVICE_ADDR_1 0x30
#define DEVICE_ADDR_2 0x5D

#define LCD_BL_PIN 19

volatile bool wifiConnectedEvent = false;
bool wifiConnectedState = false;
static uint32_t lastApiUpdateMs = 0;

static void radar_sweep_timer_cb(
    lv_timer_t *t)
{
    Radar_SweepTick();
}

void ResetAircraftCycleTimer(void)
{
    lastAircraftCycleMs =
        xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void aircraft_cycle_timer_cb(
    lv_timer_t *t)
{
    if (aircraftCycleSeconds <= 0.0f ||
        gAircraftCount < 2)
    {
        ResetAircraftCycleTimer();
        return;
    }

    uint32_t now =
        xTaskGetTickCount() * portTICK_PERIOD_MS;

    if (now - lastAircraftCycleMs >=
        (uint32_t)(aircraftCycleSeconds * 1000.0f))
    {
        Radar_SelectNext(NULL);
    }
}

static float ClampAircraftCycleSeconds(
    float seconds)
{
    if (seconds <= 0.0f)
    {
        return 0.0f;
    }

    return fminf(120.0f, fmaxf(2.0f, seconds));
}

typedef struct
{
    char ssid[33];
    int rssi;
} WifiNetwork;

static char selectedSSID[33] = "";
static char savedPassword[65] = "";
static WifiNetwork wifiNetworks[MAX_WIFI_NETWORKS];
static uint16_t wifiNetworkCount = 0;

char bootSSID[33] = {0};
char bootPass[65] = {0};

esp_err_t http_event_handler(
    esp_http_client_event_t *evt)
{
    return ESP_OK;
}

void SaveRadarSettings(
    float lat,
    float lon,
    float rangeKm,
    float pollSeconds,
    float cycleSeconds)
{
    nvs_handle_t handle;

    if (nvs_open(
            RADAR_NAMESPACE,
            NVS_READWRITE,
            &handle) == ESP_OK)
    {
        nvs_set_blob(
            handle,
            "lat",
            &lat,
            sizeof(lat));

        nvs_set_blob(
            handle,
            "lon",
            &lon,
            sizeof(lon));

        nvs_set_blob(
            handle,
            "range",
            &rangeKm,
            sizeof(rangeKm));

        nvs_set_blob(
            handle,
            "poll",
            &pollSeconds,
            sizeof(pollSeconds));

        nvs_set_blob(
            handle,
            "cycle",
            &cycleSeconds,
            sizeof(cycleSeconds));

        ESP_LOGW(
            "RADAR",
            "Saving %.4f %.4f %.1f km, poll %.1f s, cycle %.1f s",
            lat,
            lon,
            rangeKm,
            pollSeconds,
            cycleSeconds);

        esp_err_t err = nvs_commit(handle);

        ESP_LOGW(
            "RADAR",
            "commit=%s",
            esp_err_to_name(err));

        nvs_close(handle);
    }
}

static float LoadFunFactSeconds(void)
{
    nvs_handle_t handle;
    float seconds = 18.0f;

    if (nvs_open(
            RADAR_NAMESPACE,
            NVS_READONLY,
            &handle) == ESP_OK)
    {
        size_t len = sizeof(seconds);

        if (nvs_get_blob(
                handle,
                "factsec",
                &seconds,
                &len) != ESP_OK)
        {
            seconds = 18.0f;
        }

        nvs_close(handle);
    }

    return fminf(120.0f, fmaxf(3.0f, seconds));
}

static void SaveFunFactSecondsValue(
    float seconds)
{
    nvs_handle_t handle;

    if (nvs_open(
            RADAR_NAMESPACE,
            NVS_READWRITE,
            &handle) == ESP_OK)
    {
        nvs_set_blob(
            handle,
            "factsec",
            &seconds,
            sizeof(seconds));

        nvs_commit(handle);
        nvs_close(handle);
    }
}

static const char *GetCategoryName(
    int category)
{
    switch (category)
    {
    case 2:
        return "Light";

    case 3:
        return "Small";

    case 4:
        return "Large";

    case 5:
        return "Heavy Vortex";

    case 6:
        return "Heavy";

    case 8:
        return "Rotorcraft";

    case 9:
        return "Glider";

    case 14:
        return "UAV";

    default:
        return "Unknown";
    }
}

typedef struct
{
    const char *code;
    const char *city;
} AirportCity;

static const AirportCity airportCities[] =
{
    {"DEN", "Denver"}, {"PHX", "Phoenix"}, {"LAX", "Los Angeles"},
    {"APA", "Centennial"}, {"BJC", "Broomfield"}, {"FNL", "Fort Collins"},
    {"GJT", "Grand Junction"}, {"DRO", "Durango"}, {"HDN", "Steamboat"},
    {"MTJ", "Montrose"}, {"PUB", "Pueblo"}, {"LXV", "Leadville"},
    {"CEZ", "Cortez"}, {"ALS", "Alamosa"},
    {"SFO", "San Francisco"}, {"SEA", "Seattle"}, {"PDX", "Portland"},
    {"LAS", "Las Vegas"}, {"SLC", "Salt Lake City"}, {"ORD", "Chicago"},
    {"MDW", "Chicago"}, {"DFW", "Dallas"}, {"DAL", "Dallas"},
    {"IAH", "Houston"}, {"HOU", "Houston"}, {"ATL", "Atlanta"},
    {"JFK", "New York"}, {"LGA", "New York"}, {"EWR", "Newark"},
    {"BOS", "Boston"}, {"DCA", "Washington"}, {"IAD", "Washington"},
    {"BWI", "Baltimore"}, {"MIA", "Miami"}, {"FLL", "Fort Lauderdale"},
    {"MCO", "Orlando"}, {"TPA", "Tampa"}, {"MSP", "Minneapolis"},
    {"DTW", "Detroit"}, {"CLE", "Cleveland"}, {"STL", "St. Louis"},
    {"MCI", "Kansas City"}, {"AUS", "Austin"}, {"SAT", "San Antonio"},
    {"SAN", "San Diego"}, {"OAK", "Oakland"}, {"SJC", "San Jose"},
    {"SMF", "Sacramento"}, {"RNO", "Reno"}, {"ABQ", "Albuquerque"},
    {"COS", "Colorado Springs"}, {"EGE", "Vail"}, {"ASE", "Aspen"},
    {"BZN", "Bozeman"}, {"JAC", "Jackson"}, {"HNL", "Honolulu"},
    {"ANC", "Anchorage"}, {"MEM", "Memphis"}, {"BNA", "Nashville"},
    {"RDU", "Raleigh"}, {"PHL", "Philadelphia"}, {"PIT", "Pittsburgh"},
    {"IND", "Indianapolis"}, {"CMH", "Columbus"}, {"MKE", "Milwaukee"},
    {"OMA", "Omaha"}, {"OKC", "Oklahoma City"}, {"TUL", "Tulsa"},
    {"MSY", "New Orleans"}, {"JAX", "Jacksonville"}, {"RSW", "Fort Myers"},
    {"SRQ", "Sarasota"}, {"BUF", "Buffalo"}, {"ALB", "Albany"},
    {"PWM", "Portland"}, {"BDL", "Hartford"}, {"PVD", "Providence"},
    {"CYYZ", "Toronto"}, {"CYVR", "Vancouver"}, {"EGLL", "London"},
    {"EHAM", "Amsterdam"}, {"EDDF", "Frankfurt"}, {"LFPG", "Paris"},
    {"LEMD", "Madrid"}, {"LIRF", "Rome"}, {"LSZH", "Zurich"},
    {"LOWW", "Vienna"}, {"EKCH", "Copenhagen"}, {"ENGM", "Oslo"},
    {"ESSA", "Stockholm"}, {"OMDB", "Dubai"}, {"VHHH", "Hong Kong"},
    {"RJTT", "Tokyo"}, {"RJAA", "Tokyo"}, {"ZBAA", "Beijing"},
    {"ZSPD", "Shanghai"}, {"WSSS", "Singapore"}, {"YSSY", "Sydney"},
    {"YMML", "Melbourne"}, {"NZAA", "Auckland"}, {"MMMX", "Mexico City"},
    {"MMUN", "Cancun"}, {"VIDP", "Delhi"}, {"VABB", "Mumbai"},
    {"FAOR", "Johannesburg"},
};

static const AirportCity typeNames[] =
{
    {"A319", "Airbus A320"}, {"A320", "Airbus A320"}, {"A321", "Airbus A320"},
    {"A20N", "Airbus A320"}, {"A21N", "Airbus A320"}, {"A333", "Airbus widebody"},
    {"A332", "Airbus widebody"}, {"A359", "Airbus A350"}, {"A35K", "Airbus A350"},
    {"B737", "Boeing 737"}, {"B738", "Boeing 737"}, {"B739", "Boeing 737"},
    {"B38M", "Boeing 737 MAX"}, {"B39M", "Boeing 737 MAX"}, {"B73X", "Boeing 737"},
    {"B752", "Boeing 757"}, {"B753", "Boeing 757"}, {"B763", "Boeing 767"},
    {"B764", "Boeing 767"}, {"B772", "Boeing 777"}, {"B77W", "Boeing 777"},
    {"B788", "Boeing 787"}, {"B789", "Boeing 787"}, {"B78X", "Boeing 787"},
    {"B744", "Boeing 747"}, {"B748", "Boeing 747"},
    {"E170", "Embraer jet"}, {"E175", "Embraer jet"}, {"E190", "Embraer jet"},
    {"E195", "Embraer jet"}, {"E75L", "Embraer jet"},
    {"CRJ2", "CRJ regional jet"}, {"CRJ7", "CRJ regional jet"},
    {"CRJ9", "CRJ regional jet"}, {"CRJX", "CRJ regional jet"},
    {"C172", "small propeller plane"}, {"C152", "small propeller plane"},
    {"C182", "small propeller plane"}, {"C206", "small propeller plane"},
    {"SR22", "small propeller plane"}, {"S22T", "small propeller plane"},
    {"DA40", "Diamond trainer"}, {"DA42", "Diamond twin"},
    {"M20P", "Mooney"}, {"M20T", "Mooney"},
    {"PA28", "small propeller plane"}, {"PA44", "small twin-engine plane"},
    {"BE36", "Beechcraft Bonanza"}, {"BE20", "Beechcraft King Air"},
    {"C25A", "private jet"}, {"C25B", "private jet"}, {"C25C", "private jet"},
    {"C56X", "private jet"}, {"C68A", "private jet"}, {"C680", "private jet"},
    {"C750", "Citation jet"}, {"E50P", "Embraer private jet"},
    {"E55P", "Embraer private jet"}, {"PC12", "Pilatus turboprop"},
    {"TBM8", "TBM turboprop"}, {"TBM9", "TBM turboprop"},
    {"H60", "helicopter"}, {"H64", "helicopter"}, {"H65", "helicopter"},
    {"H47", "helicopter"}, {"B407", "helicopter"}, {"B429", "helicopter"},
    {"AS50", "helicopter"}, {"EC45", "helicopter"}, {"R44", "helicopter"},
    {"R66", "helicopter"}, {"H135", "helicopter"}, {"H145", "helicopter"},
    {"UH60", "helicopter"}, {"C130", "C-130 transport"}, {"GLID", "glider"},
};

static const AirportCity airlineNames[] =
{
    {"UAL", "United Airlines"}, {"SWA", "Southwest"}, {"DAL", "Delta"},
    {"AAL", "American Airlines"}, {"ASA", "Alaska Airlines"},
    {"JBU", "JetBlue"}, {"FFT", "Frontier"}, {"SKW", "SkyWest"},
    {"RPA", "Republic Airways"}, {"ENY", "Envoy Air"},
    {"EDV", "Endeavor Air"}, {"FDX", "FedEx"}, {"UPS", "UPS"},
    {"ACA", "Air Canada"}, {"WJA", "WestJet"}, {"BAW", "British Airways"},
    {"DLH", "Lufthansa"}, {"AFR", "Air France"}, {"KLM", "KLM"},
    {"UAE", "Emirates"}, {"QTR", "Qatar Airways"}, {"SIA", "Singapore Airlines"},
    {"ANA", "ANA"}, {"JAL", "Japan Airlines"}, {"CPA", "Cathay Pacific"},
    {"QFA", "Qantas"}, {"AMX", "Aeromexico"}, {"VOI", "Volaris"},
};

static const char *LookupName(
    const AirportCity *table,
    size_t count,
    const char *code)
{
    if (!code || code[0] == '\0')
    {
        return NULL;
    }

    for (size_t i = 0; i < count; i++)
    {
        if (strcmp(table[i].code, code) == 0)
        {
            return table[i].city;
        }
    }

    /* US ICAO codes are the IATA code with a leading K, e.g. KDEN -> DEN. */
    if (code[0] == 'K' && strlen(code) == 4)
    {
        return LookupName(
            table,
            count,
            code + 1);
    }

    return NULL;
}

static const char *CityForAirport(
    const char *code)
{
    const char *city =
        LookupName(
            airportCities,
            sizeof(airportCities) / sizeof(airportCities[0]),
            code);

    return city ? city : (code && code[0] ? code : NULL);
}

static const char *FriendlyType(
    const char *type)
{
    return LookupName(
        typeNames,
        sizeof(typeNames) / sizeof(typeNames[0]),
        type);
}

static const char *AirlineForCallsign(
    const char *callsign)
{
    if (!callsign || strlen(callsign) < 3)
    {
        return NULL;
    }

    char prefix[4];

    prefix[0] = callsign[0];
    prefix[1] = callsign[1];
    prefix[2] = callsign[2];
    prefix[3] = '\0';

    return LookupName(
        airlineNames,
        sizeof(airlineNames) / sizeof(airlineNames[0]),
        prefix);
}

static const char *CompassDirection(
    float heading)
{
    static const char *directions[] =
        {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};

    int index =
        ((int)((heading + 22.5f) / 45.0f)) % 8;

    if (index < 0)
    {
        index += 8;
    }

    return directions[index];
}

static float DistanceKm(
    float lat1,
    float lon1,
    float lat2,
    float lon2)
{
    const float earthRadiusKm = 6371.0f;

    float dLat =
        (lat2 - lat1) * (float)M_PI / 180.0f;

    float dLon =
        (lon2 - lon1) * (float)M_PI / 180.0f;

    float a =
        sinf(dLat / 2.0f) * sinf(dLat / 2.0f) +
        cosf(lat1 * (float)M_PI / 180.0f) *
            cosf(lat2 * (float)M_PI / 180.0f) *
            sinf(dLon / 2.0f) * sinf(dLon / 2.0f);

    return 2.0f * earthRadiusKm * atan2f(sqrtf(a), sqrtf(1.0f - a));
}

#define FUN_FACT_MAX 8
#define FUN_FACT_LEN 72

static int funFactIndex = 0;

static int BuildFunFacts(
    const Aircraft *a,
    char facts[FUN_FACT_MAX][FUN_FACT_LEN])
{
    int n = 0;

    float altFt =
        a->altitude * 3.28084f;

    float kmh =
        a->velocity * 3.6f;

    float mph =
        kmh * 0.621371f;

    float fpm =
        a->verticalRate * 196.85f;

    float distanceKm =
        DistanceKm(
            radarLat,
            radarLon,
            a->latitude,
            a->longitude);

    if (altFt > 29032.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Higher than Mt. Everest!");
    }
    else if (altFt > 2906.0f)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "About %.0f Empire State Buildings high!",
            altFt / 1453.0f);
    }
    else if (altFt > 2717.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Higher than the Burj Khalifa!");
    }
    else if (altFt > 1453.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Higher than the Empire State Building!");
    }
    else if (altFt > 100.0f)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Flying %.0f ft above the ground",
            altFt);
    }

    if (mph > 700.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Nearly the speed of sound!");
    }
    else if (mph > 140.0f)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "%.0f times faster than a cheetah!",
            mph / 70.0f);
    }
    else if (mph > 60.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Faster than a highway car!");
    }
    else if (mph > 5.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Cruising at %.0f mph", mph);
    }

    if (fpm > 150.0f)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Climbing %.0f ft every minute!",
            fpm);
    }
    else if (fpm < -150.0f)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Descending %.0f ft every minute!",
            -fpm);
    }
    else if (a->altitude > 100.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "Flying level right now");
    }

    if (distanceKm < 2.0f)
    {
        snprintf(facts[n++], FUN_FACT_LEN, "It is right overhead!");
    }
    else
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Only %.0f km from you!",
            distanceKm);
    }

    const char *arrivalCity =
        CityForAirport(a->arrivalAirport);

    const char *departureCity =
        CityForAirport(a->departureAirport);

    if (arrivalCity && a->arrivalAirport[0])
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "On its way to %s",
            arrivalCity);
    }
    else if (departureCity && a->departureAirport[0])
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "It took off from %s",
            departureCity);
    }

    const char *friendlyType =
        FriendlyType(a->type);

    if (friendlyType)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "It is a %s",
            friendlyType);
    }

    const char *airline =
        AirlineForCallsign(a->callsign);

    if (airline && n < FUN_FACT_MAX)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Flying for %s",
            airline);
    }

    if (a->reg[0] && n < FUN_FACT_MAX)
    {
        snprintf(
            facts[n++],
            FUN_FACT_LEN,
            "Tail number %s",
            a->reg);
    }

    return n;
}

static void UpdateFunFact(
    const Aircraft *a)
{
    char facts[FUN_FACT_MAX][FUN_FACT_LEN];

    int count =
        BuildFunFacts(
            a,
            facts);

    if (count <= 0)
    {
        lv_label_set_text(
            uic_LabelFunFact,
            "Look up!");
        return;
    }

    lv_label_set_text(
        uic_LabelFunFact,
        facts[funFactIndex % count]);
}

static float BearingDegrees(
    float lat1,
    float lon1,
    float lat2,
    float lon2)
{
    float dLon =
        (lon2 - lon1) * (float)M_PI / 180.0f;

    float y =
        sinf(dLon) *
        cosf(lat2 * (float)M_PI / 180.0f);

    float x =
        cosf(lat1 * (float)M_PI / 180.0f) *
            sinf(lat2 * (float)M_PI / 180.0f) -
        sinf(lat1 * (float)M_PI / 180.0f) *
            cosf(lat2 * (float)M_PI / 180.0f) *
            cosf(dLon);

    float degrees =
        atan2f(y, x) * 180.0f / (float)M_PI;

    if (degrees < 0.0f)
    {
        degrees += 360.0f;
    }

    return degrees;
}

static lv_obj_t *leftFlightLabel = NULL;
static lv_obj_t *leftAirlineLabel = NULL;
static lv_obj_t *leftDistanceLabel = NULL;
static lv_obj_t *leftUpdatedLabel = NULL;
static lv_obj_t *leftSkyCountLabel = NULL;
static lv_obj_t *leftSkyClosestLabel = NULL;
static lv_obj_t *leftSkyHighestLabel = NULL;

static lv_obj_t *CreateLeftCard(
    lv_obj_t *parent,
    int height)
{
    lv_obj_t *card =
        lv_obj_create(parent);

    lv_obj_remove_style_all(card);
    lv_obj_set_width(card, lv_pct(100));
    lv_obj_set_height(card, height);
    lv_obj_clear_flag(
        card,
        LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    ui_object_set_themeable_style_property(
        card,
        LV_PART_MAIN | LV_STATE_DEFAULT,
        LV_STYLE_BG_COLOR,
        _ui_theme_color_CardBG);

    ui_object_set_themeable_style_property(
        card,
        LV_PART_MAIN | LV_STATE_DEFAULT,
        LV_STYLE_BG_OPA,
        _ui_theme_alpha_CardBG);

    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(
        card,
        LV_FLEX_ALIGN_START,
        LV_FLEX_ALIGN_START,
        LV_FLEX_ALIGN_START);

    lv_obj_set_style_pad_all(
        card,
        8,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_pad_row(
        card,
        2,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    return card;
}

static lv_obj_t *CreateLeftLabel(
    lv_obj_t *parent,
    const char *text,
    const lv_font_t *font,
    uint32_t color,
    int height,
    lv_text_align_t align)
{
    lv_obj_t *label =
        lv_label_create(parent);

    lv_obj_set_width(label, lv_pct(100));

    if (height > 0)
    {
        lv_obj_set_height(label, height);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    }
    else
    {
        lv_obj_set_height(label, LV_SIZE_CONTENT);
    }

    lv_label_set_text(label, text);

    lv_obj_set_style_text_font(
        label,
        font,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_text_color(
        label,
        lv_color_hex(color),
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_text_align(
        label,
        align,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_text_opa(
        label,
        255,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    return label;
}

static void CreateLeftInfoPanel(void)
{
    if (!ui_ContainerLeft)
    {
        return;
    }

    lv_obj_set_style_pad_left(
        ui_ContainerLeft,
        5,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_pad_right(
        ui_ContainerLeft,
        5,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_pad_top(
        ui_ContainerLeft,
        0,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_pad_bottom(
        ui_ContainerLeft,
        0,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_set_style_pad_row(
        ui_ContainerLeft,
        4,
        LV_PART_MAIN | LV_STATE_DEFAULT);

    lv_obj_t *factCard =
        CreateLeftCard(ui_ContainerLeft, 244);

    CreateLeftLabel(
        factCard,
        "FUN FACT",
        &lv_font_montserrat_12,
        0xA8A8A8,
        0,
        LV_TEXT_ALIGN_LEFT);

    lv_obj_t *factLabel =
        CreateLeftLabel(
            factCard,
            "Look up!",
            &lv_font_montserrat_20,
            0x00F912,
            108,
            LV_TEXT_ALIGN_CENTER);

    uic_LabelFunFact = factLabel;

    CreateLeftLabel(
        factCard,
        "SELECTED PLANE",
        &lv_font_montserrat_12,
        0xA8A8A8,
        0,
        LV_TEXT_ALIGN_LEFT);

    leftFlightLabel =
        CreateLeftLabel(
            factCard,
            "No plane selected",
            &lv_font_montserrat_16,
            0xF98A00,
            0,
            LV_TEXT_ALIGN_LEFT);

    leftAirlineLabel =
        CreateLeftLabel(
            factCard,
            "",
            &lv_font_montserrat_14,
            0x00A4F9,
            0,
            LV_TEXT_ALIGN_LEFT);

    leftDistanceLabel =
        CreateLeftLabel(
            factCard,
            "",
            &lv_font_montserrat_16,
            0x00F912,
            0,
            LV_TEXT_ALIGN_LEFT);

    leftUpdatedLabel =
        CreateLeftLabel(
            factCard,
            "",
            &lv_font_montserrat_12,
            0xA8A8A8,
            0,
            LV_TEXT_ALIGN_LEFT);

    lv_obj_t *skyCard =
        CreateLeftCard(ui_ContainerLeft, 92);

    CreateLeftLabel(
        skyCard,
        "SKY RIGHT NOW",
        &lv_font_montserrat_12,
        0xA8A8A8,
        0,
        LV_TEXT_ALIGN_LEFT);

    leftSkyCountLabel =
        CreateLeftLabel(
            skyCard,
            "No planes in range",
            &lv_font_montserrat_14,
            0x00F912,
            0,
            LV_TEXT_ALIGN_LEFT);

    leftSkyClosestLabel =
        CreateLeftLabel(
            skyCard,
            "Closest ---",
            &lv_font_montserrat_14,
            0x00A4F9,
            0,
            LV_TEXT_ALIGN_LEFT);

    leftSkyHighestLabel =
        CreateLeftLabel(
            skyCard,
            "Highest ---",
            &lv_font_montserrat_14,
            0xF98A00,
            0,
            LV_TEXT_ALIGN_LEFT);

    lv_obj_update_layout(ui_ContainerLeft);

    ESP_LOGI(
        "UI",
        "Left panel: h=%d header=%d fact y=%d h=%d sky y=%d h=%d bottom=%d",
        (int)lv_obj_get_height(ui_ContainerLeft),
        (int)lv_obj_get_height(ui_Container6),
        (int)lv_obj_get_y(factCard),
        (int)lv_obj_get_height(factCard),
        (int)lv_obj_get_y(skyCard),
        (int)lv_obj_get_height(skyCard),
        (int)(lv_obj_get_y(skyCard) +
              lv_obj_get_height(skyCard)));

    lv_obj_update_layout(ui_PanelRight);

    ESP_LOGI(
        "UI",
        "Right panel: h=%d type y=%d h=%d bottom=%d",
        (int)lv_obj_get_height(ui_PanelRight),
        (int)lv_obj_get_y(ui_ContainerCardType),
        (int)lv_obj_get_height(ui_ContainerCardType),
        (int)(lv_obj_get_y(ui_ContainerCardType) +
              lv_obj_get_height(ui_ContainerCardType)));
}

static void UpdateLeftInfo(
    const Aircraft *a)
{
    if (!leftFlightLabel)
    {
        return;
    }

    if (!a)
    {
        lv_label_set_text(leftFlightLabel, "No plane selected");
        lv_label_set_text(leftAirlineLabel, "");
        lv_label_set_text(leftDistanceLabel, "");
        lv_label_set_text(leftUpdatedLabel, "");
        return;
    }

    char buf[64];

    if (a->type[0] != '\0')
    {
        snprintf(
            buf,
            sizeof(buf),
            "%s %s",
            a->callsign,
            a->type);
    }
    else
    {
        snprintf(buf, sizeof(buf), "%s", a->callsign);
    }

    lv_label_set_text(leftFlightLabel, buf);

    const char *airline =
        AirlineForCallsign(a->callsign);

    if (a->flightStatus[0] != '\0')
    {
        lv_label_set_text(leftAirlineLabel, a->flightStatus);
    }
    else if (airline)
    {
        lv_label_set_text(leftAirlineLabel, airline);
    }
    else
    {
        lv_label_set_text(
            leftAirlineLabel,
            GetCategoryName(a->category));
    }

    float distanceKm =
        DistanceKm(
            radarLat,
            radarLon,
            a->latitude,
            a->longitude);

    float bearing =
        BearingDegrees(
            radarLat,
            radarLon,
            a->latitude,
            a->longitude);

    snprintf(
        buf,
        sizeof(buf),
        "%.0f km %s of you",
        distanceKm,
        CompassDirection(bearing));

    lv_label_set_text(leftDistanceLabel, buf);

    uint32_t now =
        xTaskGetTickCount() * portTICK_PERIOD_MS;

    uint32_t ageSeconds =
        now > lastApiUpdateMs
            ? (now - lastApiUpdateMs) / 1000
            : 0;

    snprintf(
        buf,
        sizeof(buf),
        "Updated %u s ago",
        (unsigned)ageSeconds);

    lv_label_set_text(leftUpdatedLabel, buf);
}

static void UpdateSkySummary(void)
{
    if (!leftSkyCountLabel)
    {
        return;
    }

    int count = 0;
    float closestKm = 1.0e9f;
    float highestM = -1.0f;

    for (int i = 0; i < gAircraftCount; i++)
    {
        Aircraft *a = &gAircraft[i];

        if (!a->valid)
        {
            continue;
        }

        float distanceKm =
            DistanceKm(
                radarLat,
                radarLon,
                a->latitude,
                a->longitude);

        if (distanceKm > radarRangeKm)
        {
            continue;
        }

        count++;

        if (distanceKm < closestKm)
        {
            closestKm = distanceKm;
        }

        if (a->altitude > highestM)
        {
            highestM = a->altitude;
        }
    }

    char buf[48];

    snprintf(buf, sizeof(buf), "%d planes in range", count);
    lv_label_set_text(leftSkyCountLabel, buf);

    if (count > 0)
    {
        snprintf(buf, sizeof(buf), "Closest %.0f km", closestKm);
        lv_label_set_text(leftSkyClosestLabel, buf);

        snprintf(
            buf,
            sizeof(buf),
            "Highest %.0f ft",
            highestM * 3.28084f);

        lv_label_set_text(leftSkyHighestLabel, buf);
    }
    else
    {
        lv_label_set_text(leftSkyClosestLabel, "Closest ---");
        lv_label_set_text(leftSkyHighestLabel, "Highest ---");
    }
}

static void left_info_timer_cb(
    lv_timer_t *t)
{
    UpdateLeftInfo(
        Radar_GetSelectedAircraft());

    UpdateSkySummary();
}

static void fun_fact_timer_cb(
    lv_timer_t *t)
{
    funFactIndex++;

    Aircraft *a =
        Radar_GetSelectedAircraft();

    if (a)
    {
        UpdateFunFact(a);
    }
}

void GetSelectedAircraftReadout(
    char *out,
    size_t size)
{
    if (!out || size == 0)
    {
        return;
    }

    Aircraft *a =
        Radar_GetSelectedAircraft();

    if (!a)
    {
        snprintf(out, size, "no aircraft selected");
        return;
    }

    char facts[FUN_FACT_MAX][FUN_FACT_LEN];

    int count =
        BuildFunFacts(
            a,
            facts);

    const char *fact =
        count > 0 ? facts[funFactIndex % count] : "Look up!";

    const char *departure =
        CityForAirport(a->departureAirport);

    const char *arrival =
        CityForAirport(a->arrivalAirport);

    float distanceKm =
        DistanceKm(
            radarLat,
            radarLon,
            a->latitude,
            a->longitude);

    float bearing =
        BearingDegrees(
            radarLat,
            radarLon,
            a->latitude,
            a->longitude);

    uint32_t now =
        xTaskGetTickCount() * portTICK_PERIOD_MS;

    uint32_t ageSeconds =
        now > lastApiUpdateMs
            ? (now - lastApiUpdateMs) / 1000
            : 0;

    snprintf(
        out,
        size,
        "%s %s | %s > %s | %.0f ft | %.0f km/h %s | %+.0f ft/min | "
        "%.0f km %s | %us ago | %s",
        a->callsign,
        a->type,
        departure ? departure : "?",
        arrival ? arrival : "?",
        a->altitude * 3.28084f,
        a->velocity * 3.6f,
        CompassDirection(a->heading),
        a->verticalRate * 196.85f,
        distanceKm,
        CompassDirection(bearing),
        (unsigned)ageSeconds,
        fact);
}

void UpdateSelectedAircraftUI(void)
{
    lv_label_set_text_fmt(
        uic_LabelPlaneCount,
        "Planes: %d",
        gAircraftCount);

    Aircraft *a =
        Radar_GetSelectedAircraft();

    if (!a)
    {
        return;
    }

    if (a->callsign[0] != '\0')
    {
        lv_label_set_text(
            uic_LabelCraftName,
            a->callsign);
    }
    else if (a->reg[0] != '\0')
    {
        lv_label_set_text(
            uic_LabelCraftName,
            a->reg);
    }
    else
    {
        lv_label_set_text(
            uic_LabelCraftName,
            a->icao24);
    }

    const char *friendlyType =
        FriendlyType(a->type);

    char typeBuf[48];

    if (friendlyType && a->type[0] != '\0')
    {
        snprintf(
            typeBuf,
            sizeof(typeBuf),
            "%s (%s)",
            friendlyType,
            a->type);
    }
    else if (a->type[0] != '\0')
    {
        snprintf(
            typeBuf,
            sizeof(typeBuf),
            "%s",
            a->type);
    }
    else if (friendlyType)
    {
        snprintf(
            typeBuf,
            sizeof(typeBuf),
            "%s",
            friendlyType);
    }
    else
    {
        snprintf(typeBuf, sizeof(typeBuf), "Unknown");
    }

    lv_label_set_text(
        ui_LabelCraftType,
        typeBuf);

    if (a->departureAirport[0] != '\0' &&
        a->arrivalAirport[0] != '\0')
    {
        const char *departure =
            CityForAirport(a->departureAirport);
        const char *arrival =
            CityForAirport(a->arrivalAirport);

        const char *departureLabel =
            departure ? departure : "---";

        const char *arrivalLabel =
            arrival ? arrival : "---";

        /* Full city names read better, but fall back to the codes when a
         * long pair would overflow the 190 px card. */
        if (strlen(departureLabel) + strlen(arrivalLabel) > 16)
        {
            departureLabel = a->departureAirport;
            arrivalLabel = a->arrivalAirport;
        }

        lv_label_set_text_fmt(
            uic_LabelCraftOrigin,
            "%s > %s",
            departureLabel,
            arrivalLabel);

        if (a->estimatedArrival > 0)
        {
            time_t eta = (time_t)a->estimatedArrival;
            struct tm etaUtc;
            gmtime_r(&eta, &etaUtc);
            lv_label_set_text_fmt(
                ui_Label20,
                "Route ETA %02d:%02dZ",
                etaUtc.tm_hour,
                etaUtc.tm_min);
        }
        else
        {
            lv_label_set_text(ui_Label20, "Route");
        }
    }
    else if (a->arrivalAirport[0] != '\0')
    {
        const char *arrival =
            CityForAirport(a->arrivalAirport);

        lv_label_set_text(ui_Label20, "Route");
        lv_label_set_text_fmt(
            uic_LabelCraftOrigin,
            "To %s",
            arrival ? arrival : a->arrivalAirport);
    }
    else if (a->departureAirport[0] != '\0')
    {
        const char *departure =
            CityForAirport(a->departureAirport);

        lv_label_set_text(ui_Label20, "Route");
        lv_label_set_text_fmt(
            uic_LabelCraftOrigin,
            "From %s",
            departure ? departure : a->departureAirport);
    }
    else
    {
        const char *airline =
            AirlineForCallsign(a->callsign);

        if (airline)
        {
            lv_label_set_text(ui_Label20, "Airline");
            lv_label_set_text(
                uic_LabelCraftOrigin,
                airline);
        }
        else
        {
            lv_label_set_text(ui_Label20, "Origin");
            lv_label_set_text(
                uic_LabelCraftOrigin,
                a->originCountry);
        }
    }

    char buf[64];

    snprintf(
        buf,
        sizeof(buf),
        "%.0f km/h %s",
        a->velocity * 3.6f,
        CompassDirection(a->heading));

    lv_label_set_text(
        uic_LabelCraftSpeed,
        buf);

    snprintf(
        buf,
        sizeof(buf),
        "%.0f ft",
        a->altitude * 3.28084f);

    lv_label_set_text(
        uic_LabelCraftAlt,
        buf);

    float fpm =
        a->verticalRate * 196.85f;

    if (fpm > 100.0f)
    {
        lv_label_set_text(ui_Label26, "Climbing");
        snprintf(
            buf,
            sizeof(buf),
            "+%.0f ft/min",
            fpm);
    }
    else if (fpm < -100.0f)
    {
        lv_label_set_text(ui_Label26, "Descending");
        snprintf(
            buf,
            sizeof(buf),
            "%.0f ft/min",
            fpm);
    }
    else
    {
        lv_label_set_text(ui_Label26, "Climb");
        snprintf(buf, sizeof(buf), "Level");
    }

    lv_label_set_text(
        uic_LabelCraftClimb,
        buf);

    if (a->flightStatus[0] != '\0')
    {
        lv_label_set_text(
            ui_Label25,
            a->enrichmentStale ? "Status (cached)" : "Status");
        lv_label_set_text(
            uic_LabelCraftCategory,
            a->flightStatus);
    }
    else
    {
        lv_label_set_text(ui_Label25, "Category");
        lv_label_set_text(
            uic_LabelCraftCategory,
            GetCategoryName(
                a->category));
    }

    UpdateFunFact(a);
    UpdateLeftInfo(a);
}

void setUICoords()
{
    if (lvgl_port_lock(-1))
    {
        UpdateSelectedAircraftUI();

        char buf[64];

        snprintf(
            buf,
            sizeof(buf),
            "%.4f, %.4f",
            (double)radarLat,
            (double)radarLon);

        lv_label_set_text(
            uic_LabelCoords,
            buf);

        snprintf(
            buf,
            sizeof(buf),
            "Range: %.0f km",
            (double)radarRangeKm);

        lv_label_set_text(
            uic_LabelRange,
            buf);

        ESP_LOGW("RADAR", "Radar settings updated in UI");
        lvgl_port_unlock();
    }
    else
    {
        ESP_LOGW("RADAR", "Failed to lock LVGL port for updating radar settings in UI");
    }
}

bool LoadRadarSettings(
    float *lat,
    float *lon,
    float *rangeKm,
    float *pollSeconds,
    float *cycleSeconds)
{
    nvs_handle_t handle;

    if (nvs_open(
            RADAR_NAMESPACE,
            NVS_READONLY,
            &handle) != ESP_OK)
    {
        ESP_LOGW(
            "RADAR",
            "Radar settings not found, using defaults");
        return false;
    }

    size_t len = sizeof(float);

    esp_err_t e1 =
        nvs_get_blob(
            handle,
            "lat",
            lat,
            &len);

    len = sizeof(float);

    esp_err_t e2 =
        nvs_get_blob(
            handle,
            "lon",
            lon,
            &len);

    len = sizeof(float);

    esp_err_t e3 =
        nvs_get_blob(
            handle,
            "range",
            rangeKm,
            &len);

    len = sizeof(float);

    esp_err_t e4 =
        nvs_get_blob(
            handle,
            "poll",
            pollSeconds,
            &len);

    if (e4 != ESP_OK)
    {
        *pollSeconds = 25.0f;
    }

    len = sizeof(float);

    esp_err_t e5 =
        nvs_get_blob(
            handle,
            "cycle",
            cycleSeconds,
            &len);

    if (e5 != ESP_OK)
    {
        *cycleSeconds = 0.0f;
    }

    *rangeKm = fminf(200.0f, fmaxf(5.0f, *rangeKm));
    *pollSeconds = fminf(120.0f, fmaxf(10.0f, *pollSeconds));
    *cycleSeconds = ClampAircraftCycleSeconds(*cycleSeconds);

    ESP_LOGW("RADAR", "Loaded radar settings: lat=%.4f, lon=%.4f, range=%.2f km, poll=%.1f s, cycle=%.1f s",
             *lat, *lon, *rangeKm, *pollSeconds, *cycleSeconds);

    nvs_close(handle);

    return e1 == ESP_OK &&
           e2 == ESP_OK &&
           e3 == ESP_OK;
}

float GetRadarLat(void)
{
    return radarLat;
}

float GetRadarLon(void)
{
    return radarLon;
}

float GetRadarRange(void)
{
    return radarRangeKm;
}

float GetRadarPoll(void)
{
    return radarPollSeconds;
}

float GetAircraftCycle(void)
{
    return aircraftCycleSeconds;
}

float GetFunFactSeconds(void)
{
    return funFactSeconds;
}

void SetFunFactSeconds(
    float seconds)
{
    funFactSeconds = fminf(120.0f, fmaxf(3.0f, seconds));

    SaveFunFactSecondsValue(funFactSeconds);

    if (funFactTimer)
    {
        if (lvgl_port_lock(-1))
        {
            lv_timer_set_period(
                funFactTimer,
                (uint32_t)(funFactSeconds * 1000.0f));

            lv_timer_reset(funFactTimer);
            lvgl_port_unlock();
        }
    }

    ESP_LOGI(
        "RADAR",
        "Fun fact interval set to %.1f s",
        funFactSeconds);
}

void SetRadarSettings(
    float lat,
    float lon,
    float rangeKm,
    float pollSeconds,
    float cycleSeconds)
{
    radarLat = lat;
    radarLon = lon;
    radarRangeKm = fminf(200.0f, fmaxf(5.0f, rangeKm));
    radarPollSeconds = fminf(120.0f, fmaxf(10.0f, pollSeconds));
    aircraftCycleSeconds = ClampAircraftCycleSeconds(cycleSeconds);

    SaveRadarSettings(
        radarLat,
        radarLon,
        radarRangeKm,
        radarPollSeconds,
        aircraftCycleSeconds);

    ResetAircraftCycleTimer();

    Radar_SetCenter(
        radarLat,
        radarLon,
        radarRangeKm);

    setUICoords();
}

void SaveWifiCredentials(
    const char *ssid,
    const char *password)
{
    nvs_handle_t handle;

    if (nvs_open(
            WIFI_NAMESPACE,
            NVS_READWRITE,
            &handle) == ESP_OK)
    {
        nvs_set_str(handle, "ssid", ssid);
        nvs_set_str(handle, "pass", password);

        nvs_commit(handle);
        nvs_close(handle);

        ESP_LOGI("WIFI", "Credentials saved");
    }
}

bool LoadWifiCredentials(
    char *ssid,
    size_t ssidLen,
    char *password,
    size_t passLen)
{
    nvs_handle_t handle;

    if (nvs_open(
            WIFI_NAMESPACE,
            NVS_READONLY,
            &handle) != ESP_OK)
    {
        return false;
    }

    esp_err_t err1 =
        nvs_get_str(
            handle,
            "ssid",
            ssid,
            &ssidLen);

    esp_err_t err2 =
        nvs_get_str(
            handle,
            "pass",
            password,
            &passLen);

    nvs_close(handle);

    return (err1 == ESP_OK &&
            err2 == ESP_OK);
}

void ConnectToWifi(
    const char *ssid,
    const char *password)
{
    wifi_config_t wifi_config = {0};

    strncpy(
        (char *)wifi_config.sta.ssid,
        ssid,
        sizeof(wifi_config.sta.ssid));

    strncpy(
        (char *)wifi_config.sta.password,
        password,
        sizeof(wifi_config.sta.password));

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(
            WIFI_MODE_STA));

    ESP_ERROR_CHECK(
        esp_wifi_set_config(
            WIFI_IF_STA,
            &wifi_config));

    ESP_ERROR_CHECK(
        esp_wifi_connect());

    ESP_LOGI(
        "WIFI",
        "Connecting to %s",
        ssid);
}

void InitTime(void)
{
    esp_sntp_setoperatingmode(
        SNTP_OPMODE_POLL);

    esp_sntp_setservername(
        0,
        "pool.ntp.org");

    esp_sntp_init();
}

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{

    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START)
    {
        ESP_LOGI("WIFI", "STA Started");
    }

    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_CONNECTED)
    {
        ESP_LOGI("WIFI", "Connected");

        wifiConnectedEvent = true;
        wifiConnectedState = true;
    }

    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        ESP_LOGI("WIFI", "Disconnected");
        wifiConnectedEvent = true;
        wifiConnectedState = false;

        esp_wifi_connect();
    }

    if (event_base == IP_EVENT &&
        event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        char ipStr[16];

        snprintf(
            ipStr,
            sizeof(ipStr),
            IPSTR,
            IP2STR(&event->ip_info.ip));

        lv_label_set_text(
            ui_LabelIPData,
            ipStr);

        ESP_LOGW(
            "WIFI",
            "IP: %s mask: " IPSTR " gw: " IPSTR,
            ipStr,
            IP2STR(&event->ip_info.netmask),
            IP2STR(&event->ip_info.gw));

        esp_netif_t *netif =
            esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_dns_info_t dnsInfo = {0};

        if (netif &&
            esp_netif_get_dns_info(
                netif,
                ESP_NETIF_DNS_MAIN,
                &dnsInfo) == ESP_OK)
        {
            ESP_LOGW(
                "WIFI",
                "DNS: " IPSTR,
                IP2STR(&dnsInfo.ip.u_addr.ip4));
        }

        wifi_ap_record_t apInfo = {0};

        if (esp_wifi_sta_get_ap_info(&apInfo) == ESP_OK)
        {
            ESP_LOGW(
                "WIFI",
                "AP %02x:%02x:%02x:%02x:%02x:%02x ch=%d rssi=%d",
                apInfo.bssid[0],
                apInfo.bssid[1],
                apInfo.bssid[2],
                apInfo.bssid[3],
                apInfo.bssid[4],
                apInfo.bssid[5],
                apInfo.primary,
                apInfo.rssi);
        }

        ESP_LOGI(
            "WIFI",
            "heap at GOT_IP: internal=%u largest=%u psram=%u",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

        if (OpenSky_HasCredentials() || OpenSky_HasDataSource())
            lv_obj_add_flag(uic_DialogConfigReq, LV_OBJ_FLAG_HIDDEN);

        InitTime();
    }
}

static void wifi_ssid_btn_cb(
    lv_event_t *e)
{
    WifiNetwork *network =
        (WifiNetwork *)
            lv_event_get_user_data(e);

    strcpy(
        selectedSSID,
        network->ssid);

    lv_label_set_text(
        uic_wifiName,
        selectedSSID);
}

void PopulateWifiList(void)
{
    lv_obj_clean(uic_ContainerSSIDs);

    for (int i = 0; i < wifiNetworkCount; i++)
    {
        lv_obj_t *btn =
            lv_btn_create(uic_ContainerSSIDs);

        lv_obj_set_width(btn, lv_pct(90));
        lv_obj_set_height(btn, 40);

        lv_obj_t *label =
            lv_label_create(btn);

        char text[64];

        snprintf(
            text,
            sizeof(text),
            "%s (%d dBm)",
            wifiNetworks[i].ssid,
            wifiNetworks[i].rssi);

        lv_label_set_text(label, text);

        lv_obj_center(label);

        lv_obj_add_event_cb(
            btn,
            wifi_ssid_btn_cb,
            LV_EVENT_CLICKED,
            &wifiNetworks[i]);
    }
}

void ScanWifiNetworks(void)
{

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_sta();

    ESP_ERROR_CHECK(
        esp_event_handler_instance_register(
            IP_EVENT,
            IP_EVENT_STA_GOT_IP,
            &wifi_event_handler,
            NULL,
            NULL));

    ESP_ERROR_CHECK(
        esp_event_handler_instance_register(
            WIFI_EVENT,
            ESP_EVENT_ANY_ID,
            &wifi_event_handler,
            NULL,
            NULL));

    wifi_init_config_t cfg =
        WIFI_INIT_CONFIG_DEFAULT();

    ESP_ERROR_CHECK(
        esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(
        esp_wifi_set_mode(WIFI_MODE_STA));

    ESP_ERROR_CHECK(
        esp_wifi_start());

    if (LoadWifiCredentials(
            bootSSID,
            sizeof(bootSSID),
            bootPass,
            sizeof(bootPass)))
    {
        ESP_LOGI(
            "WIFI",
            "Found saved network: %s",
            bootSSID);

        ConnectToWifi(
            bootSSID,
            bootPass);

        lv_scr_load_anim(
            ui_Screen1,
            LV_SCR_LOAD_ANIM_FADE_IN,
            300,
            0,
            false);
        return;
    }
    else
    {
        ESP_LOGI(
            "WIFI",
            "No saved credentials");

        lv_obj_add_flag(
            uic_splash,
            LV_OBJ_FLAG_HIDDEN);
    }

    wifi_scan_config_t scan_config =
        {
            .ssid = NULL,
            .bssid = NULL,
            .channel = 0,
            .show_hidden = true,
            .scan_type = WIFI_SCAN_TYPE_ACTIVE};

    ESP_LOGI(TAG, "Starting WiFi scan...");

    ESP_ERROR_CHECK(
        esp_wifi_scan_start(
            &scan_config,
            true));

    uint16_t ap_count =
        DEFAULT_SCAN_LIST_SIZE;

    wifi_ap_record_t *ap_records =
        malloc(
            sizeof(wifi_ap_record_t) *
            DEFAULT_SCAN_LIST_SIZE);

    if (ap_records == NULL)
    {
        ESP_LOGE(
            TAG,
            "Failed to allocate AP list");

        return;
    }

    ESP_ERROR_CHECK(
        esp_wifi_scan_get_ap_records(
            &ap_count,
            ap_records));

    wifiNetworkCount = 0;

    ESP_LOGI(
        TAG,
        "Found %u APs",
        ap_count);

    for (int i = 0; i < ap_count; i++)
    {
        if (strlen((char *)ap_records[i].ssid) == 0)
            continue;

        if (wifiNetworkCount >= MAX_WIFI_NETWORKS)
            break;

        strncpy(
            wifiNetworks[wifiNetworkCount].ssid,
            (char *)ap_records[i].ssid,
            sizeof(wifiNetworks[wifiNetworkCount].ssid) - 1);

        wifiNetworks[wifiNetworkCount].ssid[32] = '\0';

        wifiNetworks[wifiNetworkCount].rssi =
            ap_records[i].rssi;

        ESP_LOGI(
            TAG,
            "%s (%d dBm)",
            wifiNetworks[wifiNetworkCount].ssid,
            wifiNetworks[wifiNetworkCount].rssi);

        wifiNetworkCount++;
    }

    free(ap_records);

    PopulateWifiList();
}

void wifi_connect_btn_cb(
    lv_event_t *e)
{
    const char *password =
        lv_textarea_get_text(
            uic_wifiPassword);

    strcpy(
        savedPassword,
        password);

    ConnectToWifi(
        selectedSSID,
        savedPassword);
}

// I2C init
void i2c_master_init()
{
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = I2C_MASTER_FREQ_HZ,
    };
    ESP_ERROR_CHECK(i2c_param_config(I2C_MASTER_NUM, &conf));
    ESP_ERROR_CHECK(i2c_driver_install(I2C_MASTER_NUM, conf.mode,
                                       I2C_MASTER_RX_BUF_DISABLE,
                                       I2C_MASTER_TX_BUF_DISABLE, 0));
}

// Scan a specific I2C address to see if there is a response.
bool i2c_scan_address(uint8_t address)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (address << 1) | I2C_MASTER_WRITE, true);
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);
    return ret == ESP_OK;
}

// Write a byte to a certain address
esp_err_t i2c_write_byte(uint8_t device_addr, uint8_t data)
{
    i2c_cmd_handle_t cmd = i2c_cmd_link_create();
    i2c_master_start(cmd);
    i2c_master_write_byte(cmd, (device_addr << 1) | I2C_MASTER_WRITE, true);
    i2c_master_write_byte(cmd, data, true);
    i2c_master_stop(cmd);
    esp_err_t ret = i2c_master_cmd_begin(I2C_MASTER_NUM, cmd, pdMS_TO_TICKS(100));
    i2c_cmd_link_delete(cmd);
    return ret;
}

/* TEMP DIAGNOSTIC - remove after debugging GT911 init failure */
static void i2c_bus_scan(const char *when)
{
    ESP_LOGW("I2CSCAN", "--- bus scan (%s) sda=%d scl=%d port=%d ---",
             when, I2C_MASTER_SDA_IO, I2C_MASTER_SCL_IO, I2C_MASTER_NUM);
    int found = 0;
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_scan_address(addr)) {
            ESP_LOGW("I2CSCAN", "    ACK at 0x%02X", addr);
            found++;
        }
    }
    ESP_LOGW("I2CSCAN", "--- %d device(s) responded ---", found);
}

static void ui_status_timer_cb(lv_timer_t *t)
{
    if (wifiConnectedEvent)
    {
        wifiConnectedEvent = false;

        if (wifiConnectedState)
        {

            if (lv_scr_act() == ui_Screen2)
            {
                SaveWifiCredentials(
                    selectedSSID,
                    savedPassword);

                lv_scr_load_anim(
                    ui_Screen1,
                    LV_SCR_LOAD_ANIM_FADE_IN,
                    300,
                    500,
                    false);

                lv_label_set_text(
                    uic_wifiStatus,
                    "Connected");

                lv_label_set_text(
                    uic_LabelWifiName,
                    selectedSSID);

                ESP_LOGI(
                    "WIFI",
                    "Connected newly to %s, updating Screen1 WiFi info",
                    selectedSSID);
            }
            else if (lv_scr_act() == ui_Screen1)
            {
                ESP_LOGI(
                    "WIFI",
                    "Already on Screen1, updating BOOT WiFi info");

                lv_label_set_text(
                    uic_LabelWifiName,
                    bootSSID);

                lv_label_set_text(
                    uic_LabelConnection,
                    "Connected");

                lv_obj_set_style_text_color(uic_LabelConnection, lv_color_hex(0x00FF00), 0);
            }

            OpenSky_Init();

            ESP_LOGI(
                "OpenSky",
                "Has creds: %d",
                OpenSky_HasCredentials());

            StartWebServer();
        }
        else
        {
            lv_label_set_text(
                uic_LabelConnection,
                "Disconnected");

            lv_obj_set_style_text_color(
                uic_LabelConnection,
                lv_palette_main(LV_PALETTE_RED),
                LV_PART_MAIN);
        }
    }
}

static void radar_update_timer_cb(void *pvParameters)
{
    static char json[65536];

    while (1)
    {
        if (wifiConnectedState &&
            (OpenSky_HasCredentials() || OpenSky_HasDataSource()))
        {
            float centerLat = radarLat;
            float centerLon = radarLon;
            float radiusKm = radarRangeKm;

            float latDelta =
                radiusKm / 111.0f;

            float lonDelta =
                radiusKm /
                (111.0f *
                 cosf(centerLat *
                      M_PI / 180.0f));

            float minLat =
                centerLat - latDelta;

            float maxLat =
                centerLat + latDelta;

            float minLon =
                centerLon - lonDelta;

            float maxLon =
                centerLon + lonDelta;

            if (OpenSky_GetAircraftJson(
                    minLat,
                    maxLat,
                    minLon,
                    maxLon,
                    json,
                    sizeof(json)))
            {
                OpenSky_ParseAircraft(json);

                lastApiUpdateMs =
                    xTaskGetTickCount() *
                    portTICK_PERIOD_MS;

                /* Selection only touches plain state, so reconcile even if
                 * the UI lock is busy; the caller below does the UI update. */
                Radar_ReconcileSelection();

                if (lvgl_port_lock(-1))
                {
                    UpdateSelectedAircraftUI();

                    Radar_Refresh();
                    lvgl_port_unlock();
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS((uint32_t)(radarPollSeconds * 1000.0f)));
    }
}

static void RadarPredictTask(
    void *pvParameters)
{
    while (1)
    {
        Radar_PredictAircraft();

        uint32_t now =
            xTaskGetTickCount() *
            portTICK_PERIOD_MS;

        uint32_t ageSec =
            (now - lastApiUpdateMs) / 1000;

        if (lvgl_port_lock(-1))
        {
            Radar_Refresh();
            lv_label_set_text_fmt(
                uic_LabelAPIRefresh,
                "Ref: %lus",
                ageSec);
            lvgl_port_unlock();
        }

        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void app_main()
{

    vTaskDelay(pdMS_TO_TICKS(50));

    i2c_master_init();
    vTaskDelay(pdMS_TO_TICKS(50));

    /* TEMP DIAGNOSTIC - remove after debugging GT911 init failure */
    i2c_bus_scan("before expander writes");

    i2c_write_byte(0x30, 0x18);
    i2c_write_byte(0x30, 0x10);

    /* TEMP DIAGNOSTIC - remove after debugging GT911 init failure */
    vTaskDelay(pdMS_TO_TICKS(100));
    i2c_bus_scan("after expander writes");

    gpio_reset_pin(LCD_BL_PIN);
    gpio_set_direction(LCD_BL_PIN, GPIO_MODE_OUTPUT);

    waveshare_esp32_s3_rgb_lcd_init(); // Initialize the Waveshare ESP32-S3 RGB LCD

    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(
            nvs_flash_erase());

        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    funFactSeconds = LoadFunFactSeconds();

    // Lock the mutex due to the LVGL APIs are not thread-safe
    if (lvgl_port_lock(-1))
    {
        ui_init();
        CreateLeftInfoPanel();
        lv_timer_create(
            ui_status_timer_cb,
            500,
            NULL);

        Radar_AttachToObject(
            uic_Imageradar);

        lv_timer_create(
            radar_sweep_timer_cb,
            30,
            NULL);

        lv_timer_create(
            aircraft_cycle_timer_cb,
            250,
            NULL);

        funFactTimer =
            lv_timer_create(
                fun_fact_timer_cb,
                (uint32_t)(funFactSeconds * 1000.0f),
                NULL);

        lv_timer_create(
            left_info_timer_cb,
            1000,
            NULL);

        Radar_SetCenter(
            radarLat,
            radarLon,
            radarRangeKm);

        lvgl_port_unlock();
    }

    if (!LoadRadarSettings(
            &radarLat,
            &radarLon,
            &radarRangeKm,
            &radarPollSeconds,
            &aircraftCycleSeconds))
    {
        radarLat = 13.1993f;
        radarLon = 77.7067f;
        radarRangeKm = 100.0f;
        radarPollSeconds = 25.0f;
        aircraftCycleSeconds = 0.0f;
    }

    ResetAircraftCycleTimer();

    Radar_SetCenter(
        radarLat,
        radarLon,
        radarRangeKm);

    xTaskCreate(
        radar_update_timer_cb,
        "RadarTask",
        12288,
        NULL,
        5,
        NULL);

    xTaskCreatePinnedToCore(
        RadarPredictTask,
        "RadarPredict",
        4096,
        NULL,
        1,
        NULL,
        0);

    ScanWifiNetworks();

    setUICoords();
}
