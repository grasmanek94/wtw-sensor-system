#include <ESPmDNS.h>
#include <ETH.h>
#include <SPI.h>
#include <esp_netif.h>
#include <time.h>

#include "DeviceData.hpp"
#include "GPSTime.hpp"
#include "HTTPPages.hpp"
#include "LittleFS.hpp"
#include "VentilationState.hpp"

#define COORDINATOR_VERSION "S3POE 3.0 hru350"

AsyncWebServer server(80);

bool use_static_ip = false;
IPAddress static_ip(INADDR_NONE);
IPAddress static_gateway_ip(INADDR_NONE);
IPAddress static_subnet(INADDR_NONE);
IPAddress static_primary_dns(INADDR_NONE);
IPAddress static_secondary_dns(INADDR_NONE);

#if GPS_TIME_ENABLED
gps_time gps_time_processor;
#endif

static void add_test_data();

void setup_static_ip() {
    if (global_config_data.get_static_ip().length() > 0) {
        Serial.println("Using static_ip...");
        use_static_ip = true;

        if (!static_ip.fromString(global_config_data.get_static_ip())) {
            static_ip = INADDR_NONE;
            use_static_ip = false;
            Serial.println("WARN: Cannot parse static_ip");
        }

        if (!static_gateway_ip.fromString(global_config_data.get_gateway_ip())) {
            static_gateway_ip = INADDR_NONE;
            Serial.println("WARN: Cannot parse gateway_ip");
        }

        if (!static_subnet.fromString(global_config_data.get_subnet())) {
            static_subnet = INADDR_NONE;
            Serial.println("WARN: Cannot parse subnet");
        }

        if (!static_primary_dns.fromString(global_config_data.get_primary_dns())) {
            static_primary_dns = INADDR_NONE;
            Serial.println("WARN: Cannot parse primary_dns");
        }

        if (!static_secondary_dns.fromString(global_config_data.get_secondary_dns())) {
            static_secondary_dns = INADDR_NONE;
            Serial.println("WARN: Cannot parse secondary_dns");
        }
    }
}

// Waveshare ESP32-S3-ETH, onboard W5500 (same wiring as Sensor_POE_S3).
static constexpr int eth_mosi = 11, eth_miso = 12, eth_sclk = 13;
static constexpr int eth_cs = 14, eth_int = 10, eth_rst = 9;
static SPIClass ethernet_spi(FSPI);
static String ethernet_hostname;

static void init_ethernet() {
    ethernet_hostname = global_config_data.get_device_custom_hostname();
    if (ethernet_hostname.endsWith(".local")) {
        ethernet_hostname.remove(ethernet_hostname.length() - 6);
    }
    Network.onEvent([](arduino_event_id_t event, arduino_event_info_t info) {
        if (event == ARDUINO_EVENT_ETH_START) {
            ETH.setHostname(ethernet_hostname.c_str());
            if (!ETH.enableIPv6()) {
                Serial.println(F("ETH failed to enable IPv6"));
            }
        } else if (event == ARDUINO_EVENT_ETH_GOT_IP) {
            Serial.print("Ethernet IP: ");
            Serial.println(ETH.localIP());
        } else if (event == ARDUINO_EVENT_ETH_GOT_IP6 &&
                   esp_netif_ip6_get_addr_type(&info.got_ip6.ip6_info.ip) == ESP_IP6_ADDR_IS_LINK_LOCAL) {
            const auto& address = info.got_ip6.ip6_info.ip;
            Serial.print(F("ETH Got IPv6 link-local: "));
            Serial.println(IPAddress(IPv6, reinterpret_cast<const uint8_t*>(address.addr), address.zone));
        }
    });

    ethernet_spi.begin(eth_sclk, eth_miso, eth_mosi, eth_cs);
    if (!ETH.begin(ETH_PHY_W5500, 0, eth_cs, eth_int, eth_rst, ethernet_spi)) {
        Serial.println(F("W5500 initialization failed"));
        return;
    }
    if (use_static_ip && !ETH.config(static_ip, static_gateway_ip, static_subnet, static_primary_dns, static_secondary_dns)) {
        Serial.println(F("Ethernet static IP configuration failed"));
    }
    if (!MDNS.begin(ethernet_hostname)) {
        Serial.println(F("Error setting up MDNS responder!"));
    }
}

void setup() {
	Serial.begin(115200);
	Serial.println(F("Starting..."));

    Serial.print(F("Free heap: "));
    Serial.println(String(ESP.getFreeHeap()));

    if (!littlefs_read_config()) {
        while (true) {
            Serial.println(F("Stalled"));
            delay(10000);
            ESP.restart();
        }
    }

    setup_static_ip();
    init_ethernet();
#if GPS_TIME_ENABLED
    gps_time_processor.setup();
#endif

    server.on("/get/devices", HTTP_GET, http_page_devices);
    server.on("/get/very_short", HTTP_GET, http_page_very_short_data);
    server.on("/get/short", HTTP_GET, http_page_short_data);
    server.on("/get/long", HTTP_GET, http_page_long_data);

    server.on("/update", HTTP_POST, http_api_update);
    server.on("/update", HTTP_GET, http_api_update);
    server.onNotFound(http_page_not_found);

    server.on("/heap", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(200, "text/plain", String(ESP.getFreeHeap()));
    });

    server.on("/now", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(200, "text/plain", String((unsigned long)time(NULL)));
    });

    server.on("/flash", HTTP_GET, http_page_flash);
    server.on("/flash", HTTP_POST, http_api_flash, http_api_flash_part);

    server.on("/config", HTTP_GET, http_page_config);
    server.on("/config", HTTP_POST, http_api_config);
    server.on("/itho/", HTTP_GET, http_page_itho);
    server.on("/itho/speed", HTTP_POST, http_itho_set_speed);
    server.on("/itho/join", HTTP_POST, http_itho_join);

    server.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
        request->send(200, "text/plain", 
            "/get/devices (index / id)\n"
            "/get/very_short (index / id)\n"
            "/get/short (index / id)\n"
            "/get/long (index / id)\n"
            "/update\n"
            "/heap\n"
            "/now\n"
            "/flash\n"
            "/config\n"
            "/itho/\n"
            "\nVersion: " COORDINATOR_VERSION
            "");
        });

    server.begin();

    if (global_config_data.interval < 1) {
        global_config_data.interval = 1;
    }

    //add_test_data();
}

void loop() {
#if GPS_TIME_ENABLED
    gps_time_processor.update();
#endif
    check_measurements();
    check_http_pages_deferred_reset();
}

static void add_test_data() {
	int location_id = 0;
	float rh = 0.0f;
	float temp = 0.0f;
	int co2_ppm = 0;
	int sensor_status = 0;
    String device_id = "00000000";

	if (!sensors[location_id].is_associated()) {
		sensors[location_id].associate(device_id, (SENSOR_LOCATION)location_id);
	}

	for(long sequence_number = 0; sequence_number < 100000; ++sequence_number) {
		sensors[location_id].push(co2_ppm, rh, temp, sensor_status, sequence_number);
	}
}
