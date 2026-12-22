#include "HTTPPages.hpp"

#include "DeviceData.hpp"
#include "LittleFS.hpp"
#include "VentilationState.hpp"

#include <ArduinoJson.h>
#include <ESPAsyncWebServer.h>
#include <ETH.h>
#include <Update.h>

#include <algorithm>
#include <cmath>
#include <mutex>

static const int INVALID_DEVICE_ID = -1;

static const char flash_html[] PROGMEM = R"rawliteral(
<!DOCTYPE HTML>
<html lang="en">
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta charset="UTF-8">
</head>
<body>
  <form method="POST" action="/flash" enctype="multipart/form-data"><input type="file" name="data"/><input type="submit" name="upload" value="Upload" title="Upload File"></form>
</body>
</html>
)rawliteral";

static const char config_html[] PROGMEM = R"rawliteral(
<!DOCTYPE HTML>
<html lang="en">
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta charset="UTF-8">
</head>
<body>
    <form action="/config" method="post">
	  %config_set_1%
	  %config_set_2%
	  %config_set_3%
	  %config_set_4%
	  %config_set_5%
	  %config_matrix_header%
	  %config_matrix_table_partA%
	  %config_matrix_table_partB%
	  %config_matrix_table_partC%
	  %config_matrix_table_partD%
	  %config_matrix_table_partE%
	  %config_matrix_table_partF%
	  %config_matrix_table_partG%
	  %config_matrix_table_partH%
	  %config_matrix_table_partI%
	  %config_matrix_table_partJ%
	  %config_matrix_table_partK%
	  %config_matrix_table_partL%
	  %config_matrix_table_partM%
	  %config_matrix_table_partN%
	  %config_matrix_table_partO%
	  %config_matrix_table_partP%
	  %config_matrix_table_partQ%
	  %config_matrix_table_partR%
	  %config_matrix_table_partS%
	  %config_matrix_table_partT%
	  %config_matrix_table_partU%
	  %config_matrix_footer%
      <input type="submit" value="Save + Reset ESP32">
    </form>
    <p><a href="/itho/">Itho status and manual control</a></p>
    <form action="/itho/join" method="post">
      <p>Pair within two minutes of powering on the HRU ECO 350.</p>
      <button type="submit">Pair Itho virtual remote</button>
    </form>
</body>
</html>
)rawliteral";

static const char itho_html_header[] PROGMEM = R"rawliteral(
<!DOCTYPE HTML>
<html lang="en">
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta charset="UTF-8">
  <title>Itho HRU ECO 350</title>
  <style>
    .status-table { overflow-x: auto; margin: 1em 0; }
    table { border-collapse: collapse; }
    th, td { border: 1px solid #ccc; padding: 0.35em 0.5em; white-space: nowrap; }
    th { text-align: left; }
    td { text-align: right; }
  </style>
</head>
<body>
  <h1>Itho HRU ECO 350</h1>
)rawliteral";

static const char itho_html_status_table[] PROGMEM = R"rawliteral(
  <div class="status-table">
    <table aria-label="Live HRU status">
      <thead><tr>
        <th scope="col" title="Requested fan speed reported by the HRU">Current FAN Speed %</th>
        <th scope="col" title="Measured supply fan speed">IN RPM</th>
        <th scope="col" title="Measured exhaust fan speed">OUT RPM</th>
        <th scope="col">Status</th>
        <th scope="col">Fault Code</th>
        <th scope="col">Bypass</th>
        <th scope="col">Valve</th>
        <th scope="col">Mode</th>
        <th scope="col" title="Degrees Celsius">Supply Temp</th>
        <th scope="col" title="Degrees Celsius">Exhaust Temp</th>
      </tr></thead>
      <tbody><tr>
)rawliteral";

static const char itho_html_controls[] PROGMEM = R"rawliteral(
  <form action="/itho/" method="get">
    <button type="submit">Read current speed</button>
  </form>
  <form action="/itho/speed" method="post">
    <p>Automatic control resumes when sensor demand changes.</p>
    <button type="submit" name="speed" value="low">Low</button>
    <button type="submit" name="speed" value="medium">Medium</button>
    <button type="submit" name="speed" value="high">High</button>
  </form>
  <p><a href="/config">Coordinator configuration</a></p>
</body>
</html>
)rawliteral";

static bool check_auth(AsyncWebServerRequest* request) {
	if (!request->authenticate(global_config_data.auth_user.c_str(), global_config_data.auth_password.c_str())) {
		return false;
	}
	return true;
}

void http_page_not_found(AsyncWebServerRequest* request) {
	request->send(404, "text/plain", "Not found");
}

static const char* itho_link_status(IthoHru350::ReadResult result) {
    using Result = IthoHru350::ReadResult;
    switch (result) {
    case Result::Ok:                return "HRU responding";
    case Result::Unavailable:       return "Local I2C interface unavailable";
    case Result::BusBusy:           return "Bus busy or held low";
    case Result::WriteFailed:       return "Query write failed";
    case Result::NoReply:           return "No reply from the HRU";
    case Result::InvalidReply:      return "Invalid reply from the HRU";
    case Result::UnsupportedDevice: return "Device replied with an unsupported model or firmware";
    case Result::UnsupportedFormat: return "HRU returned an empty status format";
    }
    return "Unavailable";
}

static String itho_status_value(double value, bool fixed_decimals = false) {
    if (std::isnan(value)) {
        return "Unavailable";
    }
    const unsigned int decimals = (fixed_decimals || std::trunc(value) != value) ? 2 : 0;
    return String(value, decimals);
}

void http_page_itho(AsyncWebServerRequest* request) {
    if (!check_auth(request)) {
        return request->requestAuthentication();
    }

    const auto status = read_itho_fan_status();
    const bool have_reading = status.result == IthoHru350::ReadResult::Ok;
    const char* link_status = itho_link_status(status.result);
    const struct {
        const char* key;
        double value;
        bool fixed_decimals = false;
    } fields[] = {
        {"fan_speed_percent", status.requestedFanPercent},
        {"supply_rpm", status.supplyRpm},
        {"exhaust_rpm", status.exhaustRpm},
        {"status", status.unitStatus},
        {"fault_code", status.faultCode},
        {"bypass_position", status.bypassPosition},
        {"valve_position", status.valvePosition},
        {"mode", status.mode >= 0 ? static_cast<double>(status.mode) : NAN},
        {"supply_temp_c", status.supplyTempC, true},
        {"exhaust_temp_c", status.exhaustTempC, true},
    };

    const auto* format = request->getParam("format");
    if (format && format->value() == "json") {
        JsonDocument json;
        json["i2c_status"] = link_status;
        for (const auto& field : fields) {
            if (have_reading && std::isfinite(field.value)) {
                json[field.key] = field.value;
            } else {
                json[field.key] = nullptr;
            }
        }
        auto* response = request->beginResponseStream("application/json");
        response->addHeader("Cache-Control", "no-store");
        serializeJson(json, *response);
        return request->send(response);
    }

    String page = FPSTR(itho_html_header);
    const auto* command = request->getParam("command");
    if (command && command->value() == "ack") {
        page += F("<p>Speed command acknowledged on I2C.</p>");
    } else if (command && command->value() == "error") {
        page += F("<p>Speed command could not be sent over I2C.</p>");
    }

    page += F("<dl><dt>I2C status</dt><dd>");
    page += link_status;
    page += F("</dd></dl>");
    page += FPSTR(itho_html_status_table);
    for (const auto& field : fields) {
        page += F("<td>");
        page += have_reading ? itho_status_value(field.value, field.fixed_decimals) : String("Unavailable");
        page += F("</td>");
    }
    page += F("</tr></tbody></table></div>\n");
    page += FPSTR(itho_html_controls);

    auto* response = request->beginResponse(HTTP_OK, "text/html", page.c_str());
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
}

void http_itho_set_speed(AsyncWebServerRequest* request) {
    if (!check_auth(request)) {
        return request->requestAuthentication();
    }

    using Speed = IthoHru350::Speed;
    const auto* setting = request->getParam("speed", true);
    Speed speed;
    if (setting && setting->value() == "low") {
        speed = Speed::Low;
    } else if (setting && setting->value() == "medium") {
        speed = Speed::Medium;
    } else if (setting && setting->value() == "high") {
        speed = Speed::High;
    } else {
        return request->send(HTTP_BAD_REQUEST, "text/plain", "Select low, medium or high.");
    }

    const bool sent = set_itho_manual_speed(speed);
    request->redirect(sent ? "/itho/?command=ack" : "/itho/?command=error", 303);
}

void http_itho_join(AsyncWebServerRequest* request) {
    if (!check_auth(request)) {
        return request->requestAuthentication();
    }
    if (!join_itho_remote()) {
        return request->send(503, "text/plain", "Join write failed. Check the HRU service cable and retry.");
    }
    request->send(200, "text/plain", "Join frame acknowledged on I2C. Verify the fan responds to coordinator demand.");
}

static void process_location_request_data(AsyncWebServerRequest* request, String device_id, unsigned long sequence_number, String location) {
	int location_id = location.toInt();
	float rh = 0.0f;
	float temp = 0.0f;
	int co2_ppm = 0;
	int sensor_status = 0;

	if (!sensors[location_id].is_associated()) {
		sensors[location_id].associate(device_id, (SENSOR_LOCATION)location_id);
	}

	const AsyncWebParameter* awp_rh = request->getParam("rh[" + location + "]");
	const AsyncWebParameter* awp_temp = request->getParam("temp[" + location + "]");
	const AsyncWebParameter* awp_co2 = request->getParam("co2[" + location + "]");
	const AsyncWebParameter* awp_status = request->getParam("status[" + location + "]");

	if (awp_rh) {
		rh = awp_rh->value().toFloat();
	}

	if (awp_temp) {
		temp = awp_temp->value().toFloat();
	}

	if (awp_co2) {
		co2_ppm = awp_co2->value().toInt();
	}

	if (awp_status) {
		sensor_status = awp_status->value().toInt();
	}

	sensors[location_id].push(co2_ppm, rh, temp, sensor_status, sequence_number);
}

void http_api_update(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return;
	}

	const AsyncWebParameter* param = request->getParam("deviceId");
	if (!param || param->value().length() < 1) {
		request->send(HTTP_BAD_REQUEST, "text/plain", "Missing 'deviceId'");
		return;
	}

	String device_id = param->value();

	param = request->getParam("seqnr");
	if (!param || param->value().length() < 1) {
		request->send(HTTP_BAD_REQUEST, "text/plain", "Missing 'seqnr'");
		return;
	}

	unsigned long sequence_number = param->value().toInt();

	int counter = 0;
	int params = request->params();
	for (int i = 0; i < params; i++) {
		const AsyncWebParameter* p = request->getParam(i);
		if (p->name() == "loc") {
			if (++counter == MAX_LOCATIONS_PER_DEVICE) {
				request->send(HTTP_UNPROCESSABLE_CONTENT, "text/plain", "Maximum locations per report exceeded");
				return;
			}

			int location_id = p->value().toInt();

			if (location_id < 0 || location_id >= SENSORS_COUNT) {
				request->send(HTTP_UNPROCESSABLE_CONTENT, "text/plain", "Unknown location id: " + p->value());
				return;
			}

			if (sensors[location_id].is_associated() && sensors[location_id].id != device_id) {
				request->send(HTTP_UNPROCESSABLE_CONTENT, "text/plain", "Another sensor has already associated with location " + p->value());
				return;
			}

			if (!request->getParam("rh[" + p->value() + "]") &&
				!request->getParam("temp[" + p->value() + "]") &&
				!request->getParam("co2[" + p->value() + "]") &&
				!request->getParam("status[" + p->value() + "]")) {
				request->send(HTTP_BAD_REQUEST, "text/plain", "Location contains no parameters at all: rh[" + p->value() + "], temp[" + p->value() + "], co2[" + p->value() + "], status[" + p->value() + "]");
				return;
			}
		}
	}

	for (int i = 0; i < params; i++) {
		const AsyncWebParameter* p = request->getParam(i);
		if (p->name() == "loc") {
			process_location_request_data(request, device_id, sequence_number, p->value());
		}
	}

	request->send(HTTP_OK, "text/plain");
}

static int get_sensor_index(AsyncWebServerRequest* request) {
	const AsyncWebParameter* param = request->getParam("loc");
	if (param && param->value().length() > 0) {
		int location_id = param->value().toInt();
		if (location_id < 0 || location_id >= SENSORS_COUNT) {
			return INVALID_DEVICE_ID;
		}

		return location_id;
	}

	param = request->getParam("index");
	if (param && param->value().length() > 0) {
		int location_id = param->value().toInt();
		if (location_id < 0 || location_id >= SENSORS_COUNT) {
			return INVALID_DEVICE_ID;
		}

		return location_id;
	}

	return INVALID_DEVICE_ID;
}

void http_page_devices(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	String devices = sensors[0].getHeaders();

	int location_id = get_sensor_index(request);
	if (location_id != INVALID_DEVICE_ID) {
		devices += sensors[location_id].toString(location_id);
		return request->send(HTTP_OK, "text/plain", devices);
	}

	for (int i = 0; i < SENSORS_COUNT; ++i) {
		devices += sensors[i].toString(i);
	}

	request->send(HTTP_OK, "text/plain", devices);
}

static size_t process_chunked_response_input_data(
	uint8_t* buffer, size_t maxLen, size_t index,
	int* entry_idx, RingBufInterface<measurement_entry>* input_data,
	std::mutex* mtx_input_data, bool updates_only_sequence_number, 
	bool updates_only_timestamp, unsigned long sequence_number, 
	unsigned long timestamp) {

	if (entry_idx == nullptr) {
		return 0;
	}

	ring_mutex_guard guard{*mtx_input_data};

	maxLen = std::min((size_t)2048, maxLen);

	size_t written_len = 0;
	while (true) {
		if ((*entry_idx) >= input_data->size()) {
			delete entry_idx;
			return written_len;
		}

		String data("");

		if (*entry_idx == 0) {
			data += input_data->at(*entry_idx).getHeaders();
		}

		size_t current_len = data.length();

		if ((!updates_only_sequence_number && !updates_only_timestamp) ||
			(updates_only_sequence_number && input_data->at(*entry_idx).sequence_number > sequence_number) ||
			(updates_only_timestamp && input_data->at(*entry_idx).relative_time > timestamp)) {

			data += input_data->at(*entry_idx).toString();
			current_len = data.length();
		}

		size_t total_len = written_len + current_len;

		if (total_len > maxLen) {
			Serial.println("(written_len + current_len) > maxLen");
			Serial.print("(");
			Serial.print(written_len);
			Serial.print(" + ");
			Serial.print(current_len);
			Serial.print(") > ");
			Serial.println(maxLen);

			// no point in writing more here, this shouldn't be ever called though.
			// logic to make this work will be difficult, and I'm lazy (GoodEnough(TM))
			delete entry_idx;
			return 0;
		}

		if (current_len > 0) {
			memcpy(buffer, data.c_str(), current_len);
			buffer += current_len;
		}
		written_len = total_len;

		++(*entry_idx);

		if ((*entry_idx) < input_data->size()) {
			/* Check if the next entry can also be added, if yes, do so */
			if ((input_data->at(*entry_idx).toString().length() + written_len) < maxLen) {
				continue;
			}
		}

		if (written_len == 0) {
			delete entry_idx;
		}

		return written_len;
	}
}

static void dump_measurements_data(AsyncWebServerRequest* request, RingBufInterface<measurement_entry>* input_data, std::mutex* mtx_input_data) {
	if (input_data->isEmpty()) {
		return request->send(HTTP_OK_NO_CONTENT, "text/plain");
	}

	bool updates_only_sequence_number = false;
	unsigned long sequence_number = 0;

	const AsyncWebParameter* param = request->getParam("seqnr");
	if (param && param->value().length() > 0) {
		sequence_number = param->value().toInt();
		updates_only_sequence_number = true;
	}

	bool updates_only_timestamp = false;
	unsigned long relative_time = 0;

	param = request->getParam("time");
	if (param && param->value().length() > 0) {
		relative_time = param->value().toInt();
		updates_only_timestamp = true;
	}

	int* entry_idx = new int;
	*entry_idx = 0;

	AsyncWebServerResponse* response = request->beginChunkedResponse("text/plain", [entry_idx, input_data, mtx_input_data, updates_only_sequence_number, sequence_number, updates_only_timestamp, relative_time](uint8_t* buffer, size_t maxLen, size_t index) -> size_t {
		return process_chunked_response_input_data(buffer, maxLen, index, entry_idx, input_data, mtx_input_data, updates_only_sequence_number, updates_only_timestamp, relative_time, sequence_number);
		});

	response->setCode(HTTP_OK);
	response->setContentType("text/plain");

	request->send(response);
}

void http_page_very_short_data(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	int location_id = get_sensor_index(request);
	if (location_id == INVALID_DEVICE_ID) {
		return request->send(HTTP_BAD_REQUEST, "text/plain");
	}

	dump_measurements_data(request, &(sensors[location_id].very_short_data), &(sensors[location_id].mtx_very_short_data));
}

void http_page_short_data(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	int location_id = get_sensor_index(request);
	if (location_id == INVALID_DEVICE_ID) {
		return request->send(HTTP_BAD_REQUEST, "text/plain");
	}

	dump_measurements_data(request, &(sensors[location_id].short_data), &(sensors[location_id].mtx_short_data));
}

void http_page_long_data(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	int location_id = get_sensor_index(request);
	if (location_id == INVALID_DEVICE_ID) {
		return request->send(HTTP_BAD_REQUEST, "text/plain");
	}

	dump_measurements_data(request, &(sensors[location_id].long_data), &(sensors[location_id].mtx_long_data));
}

String http_page_flash_processor(const String& var) {
	return String();
}

void http_page_flash(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	request->send(200, "text/html", flash_html, http_page_flash_processor);
}

void http_api_flash(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	ESP.restart();
}

void http_api_flash_part(AsyncWebServerRequest* request, String filename, size_t index, uint8_t* data, size_t len, bool final) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

	if (index == 0) {
		if (!Update.begin(UPDATE_SIZE_UNKNOWN)) { //start with max available size
			Update.printError(Serial);
			request->redirect("/flash?status=error&message=" + String(Update.errorString()));
		}
	}

	if (len) {
		if (Update.write(data, len) != len) {
			Update.printError(Serial);
			request->redirect("/flash?status=error&message=" + String(Update.errorString()));
		}
	}

	if (final) {
		if (Update.end(true)) { //true to set the size to the current progress
			request->redirect("/flash?status=success");
		}
		else {
			Update.printError(Serial);
			request->redirect("/flash?status=error&message=" + String(Update.errorString()));
		}
	}
}

static String html_encode(String data) {
	const char* p = data.c_str();
	String rv = "";
	while (p && *p) {
		char escapeChar = *p++;
		switch (escapeChar) {
		case '&': rv += "&amp;"; break;
		case '<': rv += "&lt;"; break;
		case '>': rv += "&gt;"; break;
		case '"': rv += "&quot;"; break;
		case '\'': rv += "&#x27;"; break;
		case '/': rv += "&#x2F;"; break;
		default: rv += escapeChar; break;
		}
	}
	return rv;
}

static String add_form_label(String id, String name, String value) {
	return "<label for=\"" + id + "\">" + name + ":</label><br>\n"
		"<input type=\"text\" id=\"" + id + "\" name=\"" + id + "\" value=\"" + html_encode(value) + "\"><br>\n";
}

String config_html_processor(const String& var)
{

#define ADD_OPTION(name, description)  html += add_form_label(#name, description, String(global_config_data. name))
#define ADD_OPTION_FUNC(name, description)  html += add_form_label(#name, description, String(global_config_data.get_##name()))
#define ADD_OPTION_CO2(idx, name, state)  html += add_form_label("co2_ppm_" #name #idx, "co2_ppm_" #name " (State " #state ")", String(global_config_data. idx. name))
#define ADD_OPTION_FULL_CO2(idx, state) \
	ADD_OPTION_CO2(idx, low, state); \
	ADD_OPTION_CO2(idx, medium, state); \
	ADD_OPTION_CO2(idx, high, state)

	String html{};
	if(var == "config_set_1") {
		ADD_OPTION_FUNC(device_custom_hostname, "Custom Hostname");
		ADD_OPTION(auth_user, "API User");
		ADD_OPTION(auth_password, "API Password");
		ADD_OPTION(interval, "Update Interval (s)");
	}
	else if(var == "config_set_2") {
		ADD_OPTION(rh_high, "rh_high");
		ADD_OPTION(rh_medium, "rh_medium");
		ADD_OPTION(rh_low, "rh_low");
		ADD_OPTION_FUNC(static_ip, "Static IP Address");
		ADD_OPTION_FUNC(gateway_ip, "Gateway IP Address");
		ADD_OPTION_FUNC(subnet, "Subnet Mask");
		ADD_OPTION_FUNC(primary_dns, "Primary DNS IP Address");
		ADD_OPTION_FUNC(secondary_dns, "Secondary DNS IP Address");	
		String ipv6 = ETH.hasLinkLocalIPv6() ? html_encode(ETH.linkLocalIPv6().toString(true)) : String("Unavailable");
		// Keep the scope suffix literal when it crosses a template buffer boundary.
		ipv6.replace("%", "&#37;");
		html += "<label for=\"ipv6_link_local\">IPv6 Link-Local Address</label><br>\n"
			"<input type=\"text\" id=\"ipv6_link_local\" value=\"" + ipv6 + "\" readonly><br>\n";
	}
	else if(var == "config_set_3") {
		ADD_OPTION(use_rh_headroom_mode, "Use relative humidity headroom calculations to try to save power, requires presence of outside/inlet temp & RH sensor (mapped to location SENSOR_LOCATION::NEW_AIR_INLET)");
		ADD_OPTION(rh_attainable_headroom_high, "(Current RH - Possible RH) : HIGH");
		ADD_OPTION(rh_attainable_headroom_medium, "(Current RH - Possible RH) : MEDIUM");
		ADD_OPTION(rh_attainable_headroom_low, "(Current RH - Possible RH) : LOW");
	}
	else if(var == "config_set_4") {
		ADD_OPTION(rh_headroom_mode_rh_medium_bound, "When ventilation state is HIGH but RH is below medium bound, force MEDIUM RH ventilationstate");
		ADD_OPTION(rh_headroom_mode_rh_low_bound, "When ventilation state is MEDIUM but RH is below low bound, force LOW RH ventilation state");
		ADD_OPTION(use_gps_time, "Use GPS time");
		ADD_OPTION_FUNC(gps_time_uart_nr, "GPS time UART nr");
		ADD_OPTION_FUNC(gps_baud, "GPS baud rate");
		ADD_OPTION(use_average_temp_for_co2, "Use average temperature for CO2 matrix, instead of per-sensor temperature");
	}
	else if(var == "config_set_5") {
		html += "<br>";
		ADD_OPTION_FULL_CO2(aggressive_co2_state, "Aggressive");
		html += "<br>";
		ADD_OPTION_FULL_CO2(conservative_co2_state, "Conservative");
		html += "<br>";
	}
	else if(var == "config_matrix_header") {
		// empty on purpose
	}
	else if(var.startsWith("config_matrix_table_part")) {
		int matrix_y = (int)(var[strlen("config_matrix_table_part")] - 'A');
		if(matrix_y < 0 || matrix_y >= CO2_MATRIX_SIDE_LENGTH) {
			return html;
		}
		// empty on purpose
	}
	else if(var == "config_matrix_footer") {
		// empty on purpose
	}

#undef ADD_OPTION_FULL_CO2
#undef ADD_OPTION_CO2
#undef ADD_OPTION_FUNC
#undef ADD_OPTION

	return html;
}

void http_page_config(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}	

	AsyncWebServerResponse *response = request->beginResponse(200, "text/html", config_html, config_html_processor);
	request->send(response);
}

bool perform_deferred_reset = false;

void http_api_config(AsyncWebServerRequest* request) {
	if (!check_auth(request)) {
		return request->requestAuthentication();
	}

#define PARSE_ENTRY(name, conversion) param = request->getParam(#name, true); \
    if (!param) { \
        return request->send(HTTP_BAD_REQUEST, "text/html", "!" #name); \
    } \
    global_config_data. name = param->value() conversion; \
    Serial.println(global_config_data. name)

#define PARSE_ENTRY_FUNC(name, conversion) param = request->getParam(#name, true); \
    if (!param) { \
        return request->send(HTTP_BAD_REQUEST, "text/html", "!" #name); \
    } \
    global_config_data.set_##name(param->value() conversion); \
    Serial.println(global_config_data.get_##name())

#define PARSE_ENTRY_CO2_STATE(idx, name) param = request->getParam("co2_ppm_" #name #idx, true); \
    if (!param) { \
        return request->send(HTTP_BAD_REQUEST, "text/html", "!" "co2_ppm_" #name #idx); \
    } \
    global_config_data. idx . name = param->value().toInt(); \
    Serial.println(global_config_data. idx . name)

#define PARSE_ENTRY_CO2_MATRIX(x, y) param = request->getParam(String(y) + "-" + String(x), true); \
    if (!param) { \
        return request->send(HTTP_BAD_REQUEST, "text/html", "!" + String(y) + "-" + String(x)); \
    } \
	Serial.print(y);\
	Serial.print('-');\
	Serial.println(x);\
    global_config_data.co2_matrix[y][x] = param->value().toInt(); \
    Serial.println(global_config_data.co2_matrix[y][x])

#define PARSE_ENTRY_CO2_STATE_SET(idx) \
	PARSE_ENTRY_CO2_STATE(idx, low); \
	PARSE_ENTRY_CO2_STATE(idx, medium); \
	PARSE_ENTRY_CO2_STATE(idx, high)

#define PARSE_ENTRY_STR_FUNC(name) PARSE_ENTRY_FUNC(name, )
#define PARSE_ENTRY_INT_FUNC(name) PARSE_ENTRY_FUNC(name, .toInt())
#define PARSE_ENTRY_STR(name) PARSE_ENTRY(name, )
#define PARSE_ENTRY_INT(name) PARSE_ENTRY(name, .toInt())
#define PARSE_ENTRY_FLOAT(name) PARSE_ENTRY(name, .toFloat())

	const AsyncWebParameter* param = nullptr;

	PARSE_ENTRY_STR_FUNC(device_custom_hostname);

	PARSE_ENTRY_STR(auth_user);
	PARSE_ENTRY_STR(auth_password);

	PARSE_ENTRY_INT(interval);

	PARSE_ENTRY_FLOAT(rh_high);
	PARSE_ENTRY_FLOAT(rh_medium);
	PARSE_ENTRY_FLOAT(rh_low);

	PARSE_ENTRY_STR_FUNC(static_ip);
	PARSE_ENTRY_STR_FUNC(gateway_ip);
	PARSE_ENTRY_STR_FUNC(subnet);
	PARSE_ENTRY_STR_FUNC(primary_dns);
	PARSE_ENTRY_STR_FUNC(secondary_dns);

	PARSE_ENTRY_INT(use_rh_headroom_mode);
	PARSE_ENTRY_FLOAT(rh_attainable_headroom_high);
	PARSE_ENTRY_FLOAT(rh_attainable_headroom_medium);
	PARSE_ENTRY_FLOAT(rh_attainable_headroom_low);
	PARSE_ENTRY_FLOAT(rh_headroom_mode_rh_medium_bound);
	PARSE_ENTRY_FLOAT(rh_headroom_mode_rh_low_bound);

	PARSE_ENTRY_INT(use_gps_time);
	PARSE_ENTRY_INT_FUNC(gps_time_uart_nr);
	PARSE_ENTRY_INT_FUNC(gps_baud);
	PARSE_ENTRY_INT(use_average_temp_for_co2);

	PARSE_ENTRY_CO2_STATE_SET(aggressive_co2_state);
	PARSE_ENTRY_CO2_STATE_SET(conservative_co2_state);

#undef PARSE_ENTRY_CO2_MATRIX
#undef PARSE_ENTRY_CO2_STATE
#undef PARSE_ENTRY_CO2_STATE_SET
#undef PARSE_ENTRY_FLOAT
#undef PARSE_ENTRY_INT
#undef PARSE_ENTRY_STR
#undef PARSE_ENTRY_INT_FUNC
#undef PARSE_ENTRY_STR_FUNC
#undef PARSE_ENTRY_FUNC
#undef PARSE_ENTRY

	littlefs_write_config();
	LittleFS.end();
	
	Serial.print(F("Free heap: "));
    Serial.println(String(ESP.getFreeHeap()));

	if (!littlefs_read_config()) {
		request->send(HTTP_BAD_REQUEST, "text/html");
	} else {
		request->send(HTTP_OK, "text/html");
	}

	perform_deferred_reset = true;
}

void check_http_pages_deferred_reset() {
	if(perform_deferred_reset) {
		perform_deferred_reset = false;
		delay(10000);
		LittleFS.end();
		ESP.restart();
	}
}
