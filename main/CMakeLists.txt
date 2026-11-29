idf_component_register(SRCS "main.c" "led_effects.c" "wifi_sta.c" "ota_client.c" "ota_server.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_app_format app_update log esp_partition led_strip esp_wifi esp_wifi_remote esp_hosted esp_event esp_netif nvs_flash esp_http_client esp_http_server espressif__esp_delta_ota json)
