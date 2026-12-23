idf_component_register(
    SRCS "chat_app.c"
         "chat_ui.c"
         "ui_draw.c"
         "chart_ui.c"
         "chat_net.c"
         "chat_relay.c"
         "chat_settings.c"
         "chat_log.c"
         "adv_art.c"
         "adv_render.c"
         "adv_ui.c"
         "../assets/fonts/app_font_tc16.c"
         "../assets/fonts/app_font_cubic12.c"
         "../assets/fonts/app_font_chakra13.c"
         "../assets/fonts/app_font_cur.c"
         "../assets/avatar/avatar_img.c"
         "../assets/avatar/egg_img.c"
         "../assets/avatar/avatar_wink.c"
         "../assets/avatar/avatar_mood.c"
         "../assets/avatar/avatar_hearts.c"
         "../assets/avatar/avatar_glasses.c"
         "../assets/avatar/adv_face.c"
    INCLUDE_DIRS "."
    EMBED_FILES "../assets/test/q01.ulaw" "../assets/test/q02.ulaw" "../assets/test/q03.ulaw" "../assets/test/q04.ulaw" "../assets/test/q05.ulaw" "../assets/test/q06.ulaw" "../assets/test/q07.ulaw" "../assets/test/q08.ulaw" "../assets/test/q09.ulaw" "../assets/test/q10.ulaw"
    REQUIRES bsp esp_event esp_netif esp_wifi nvs_flash esp_http_client esp_http_server tcp_transport
             esp-tls mbedtls esp_timer esp_hw_support hal esp_driver_usb_serial_jtag esp_partition spi_flash
             chmorgan__esp-libhelix-mp3
)
