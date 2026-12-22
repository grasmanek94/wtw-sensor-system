<?php

function readViewerSettings($path)
{
    $settings = [];
    if (!is_file($path)) {
        return $settings;
    }

    foreach (file($path, FILE_IGNORE_NEW_LINES | FILE_SKIP_EMPTY_LINES) as $line) {
        $line = trim($line);
        if (strpos($line, '#') === 0 || strpos($line, '=') === false) {
            continue;
        }
        [$key, $value] = explode('=', $line, 2);
        $settings[trim($key)] = trim(trim($value), '"\'');
    }
    return $settings;
}

$settings = readViewerSettings(__DIR__ . '/.env');
$previous = readViewerSettings(__DIR__ . '/../CoordinatorViewerWeb/.env');
$environment = getenv();
$coordinatorUrl = $environment['COORDINATOR_URL'] ?? $settings['COORDINATOR_URL'] ?? 'http://192.168.2.218';
$username = $environment['COORDINATOR_USERNAME'] ?? $settings['COORDINATOR_USERNAME'] ?? $settings['USERNAME'] ?? $previous['USERNAME'] ?? '';
$password = $environment['COORDINATOR_PASSWORD'] ?? $settings['COORDINATOR_PASSWORD'] ?? $settings['PASSWORD'] ?? $previous['PASSWORD'] ?? '';
