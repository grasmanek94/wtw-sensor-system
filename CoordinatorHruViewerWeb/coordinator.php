<?php

require __DIR__ . '/env.php';

header('Cache-Control: no-store');
header('Content-Type: text/plain; charset=UTF-8');

$endpoint = $_GET['query'] ?? '';
$method = $_SERVER['REQUEST_METHOD'];
$speed = null;

if ($method === 'POST' && $endpoint === '/itho/speed') {
    $type = explode(';', $_SERVER['CONTENT_TYPE'] ?? '', 2)[0];
    $body = json_decode(file_get_contents('php://input'), true);
    $speed = $body['speed'] ?? null;
    if (strtolower(trim($type)) !== 'application/json' || !in_array($speed, ['low', 'medium', 'high'], true)) {
        http_response_code(400);
        echo 'Select low, medium or high.';
        return;
    }
} elseif ($method !== 'GET' || !is_string($endpoint) || !(
    in_array($endpoint, ['/now', '/get/devices', '/itho/?format=json'], true) ||
    preg_match('~\A/get/(devices|long|short|very_short)\?loc=[0-5]\z~', $endpoint)
)) {
    http_response_code(400);
    echo 'Unsupported coordinator request.';
    return;
}

$curl = curl_init(rtrim($coordinatorUrl, '/') . $endpoint);
curl_setopt_array($curl, [
    CURLOPT_RETURNTRANSFER => true,
    CURLOPT_FOLLOWLOCATION => false,
    CURLOPT_USERPWD => "$username:$password",
    CURLOPT_PROXY => '',
    CURLOPT_CONNECTTIMEOUT => 3,
    CURLOPT_TIMEOUT => 8,
]);
if ($speed !== null) {
    // Keep the redirect so the viewer can tell an I2C acknowledgement from a failure.
    curl_setopt($curl, CURLOPT_POSTFIELDS, http_build_query(['speed' => $speed]));
}

$response = curl_exec($curl);
if ($response === false) {
    http_response_code(502);
    echo 'Could not reach the HRU coordinator.';
    return;
}

$status = curl_getinfo($curl, CURLINFO_HTTP_CODE);
if ($speed !== null && $status < 400) {
    $redirect = curl_getinfo($curl, CURLINFO_REDIRECT_URL);
    if ($status === 303 && parse_url($redirect, PHP_URL_PATH) === '/itho/' &&
        parse_url($redirect, PHP_URL_QUERY) === 'command=ack') {
        http_response_code(204);
    } else {
        http_response_code(502);
        echo 'The HRU did not acknowledge the speed command.';
    }
    return;
}

http_response_code($status);
header('Content-Type: ' . (curl_getinfo($curl, CURLINFO_CONTENT_TYPE) ?: 'text/plain'));
echo $response;
