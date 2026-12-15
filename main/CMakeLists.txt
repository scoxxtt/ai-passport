idf_component_register(
    SRCS "chat_app.c"
         "chat_ui.c"
         "chat_net.c"
         "chat_relay.c"
         "chat_settings.c"
         "chat_log.c"
         "../assets/fonts/app_font_tc16.c"
         "../assets/fonts/app_font_cubic12.c"
         "../assets/fonts/app_font_chakra13.c"
         "../assets/avatar/avatar_img.c"
         "../assets/avatar/egg_img.c"
    INCLUDE_DIRS "."
    EMBED_FILES "../assets/test/test_question.ulaw"
    REQUIRES bsp esp_event esp_netif esp_wifi nvs_flash esp_http_client esp_http_server
             esp-tls mbedtls esp_timer esp_hw_support hal esp_driver_usb_serial_jtag
             chmorgan__esp-libhelix-mp3
)
