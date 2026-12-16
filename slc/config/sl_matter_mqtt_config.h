#ifndef SL_MATTER_MQTT_CONFIG
#define SL_MATTER_MQTT_CONFIG

// <<< Use Configuration Wizard in Context Menu >>>

// <q SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES> Enable MQTT bridge default values
// <i> Default: 0
#define SL_MATTER_ENABLE_MQTT_BRIDGE_DEFAULT_VALUES 0

// <s.128 SL_MATTER_MQTT_BROKER_ENDPOINT> MQTT endpoint
// <i> DNS name or IPv4 of the MQTT broker, e.g. "192.168.1.139" or "example.com"
// <i> Default: ""
#define SL_MATTER_MQTT_BROKER_ENDPOINT ""

// <o SL_MATTER_MQTT_BROKER_PORT> MQTT broker port
// <i> Use 8883 for TLS, 1883 for plain MQTT
// <i> Default: 8883
#define SL_MATTER_MQTT_BROKER_PORT 8883

// <q SL_MATTER_MQTT_TLS_ENABLED> Enable MQTT TLS
// <i> Default: 1
#define SL_MATTER_MQTT_TLS_ENABLED 1

// <s.128 SL_MATTER_MQTT_TLS_HOSTNAME> MQTT TLS hostname
// <i> Hostname for TLS SNI / cert check. Should match broker cert CN/SAN.
// <i> Default: same as broker endpoint when left as a concrete hostname string
#define SL_MATTER_MQTT_TLS_HOSTNAME SL_MATTER_MQTT_BROKER_ENDPOINT

// <s.2048 SL_MATTER_MQTT_TLS_CA_CERTIFICATE > MQTT TLS CA certificate
// <i> MQTT TLS CA certificate, e.g. string to load compiled in certificate
// <i> Default: ""
#define SL_MATTER_MQTT_TLS_CA_CERTIFICATE ""

// <s.2048 SL_MATTER_MQTT_TLS_CLIENT_KEY > MQTT TLS client key
// <i> MQTT TLS client key, e.g. string to load compiled in key
// <i> Default: ""
#define SL_MATTER_MQTT_TLS_CLIENT_KEY ""

// <s.2048 SL_MATTER_MQTT_TLS_CLIENT_CERTIFICATE > MQTT TLS client certificate
// <i> MQTT TLS client certificate, e.g. string to load compiled in certificate
// <i> Default: ""
#define SL_MATTER_MQTT_TLS_CLIENT_CERTIFICATE ""

// <s.64 SL_MATTER_MQTT_CLIENT_ID> MQTT client ID
// <i> Default: "matter-mqtt-client"
#define SL_MATTER_MQTT_CLIENT_ID "matter-mqtt-client"

// <o SL_MATTER_MQTT_CLIENT_PORT> MQTT client local port
// <i> Default: 5003
#define SL_MATTER_MQTT_CLIENT_PORT 5003

// <s.64 SL_MATTER_MQTT_CLIENT_USERNAME> MQTT username
// <i> Leave empty if unused
// <i> Default: ""
#define SL_MATTER_MQTT_CLIENT_USERNAME ""

// <s.64 SL_MATTER_MQTT_CLIENT_PASSWORD> MQTT password
// <i> Leave empty if unused
// <i> Default: ""
#define SL_MATTER_MQTT_CLIENT_PASSWORD ""

// <o SL_MATTER_MQTT_RECONNECT_INTERVAL_MS> MQTT broker reconnect base interval (ms)
// <i> Base delay for exponential backoff when Connect fails (broker down / unreachable).
// <i> Delay = interval * (1 << retryCount). Default matches Wi-Fi station reconnect (5000).
// <i> Default: 5000
#define SL_MATTER_MQTT_RECONNECT_INTERVAL_MS 5000

// <o SL_MATTER_MQTT_RECONNECT_MAX_BACKOFF> MQTT broker reconnect max backoff shift
// <i> Caps retryCount used in (1 << retryCount). Max delay = interval * (1 << max).
// <i> Default: 5 (up to 32x base interval)
#define SL_MATTER_MQTT_RECONNECT_MAX_BACKOFF 5

// <<< end of configuration section >>>

#endif // SL_MATTER_MQTT_CONFIG
