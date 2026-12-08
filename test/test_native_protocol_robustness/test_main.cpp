#include <unity.h>
#include <string.h>
#include "packet_codec.h"
#include "dedup_filter.h"

// Compile the same sources as the existing native suite.
#include "../../embedded/src/protocol/packet_codec.cpp"
#include "../../embedded/src/protocol/dedup_filter.cpp"

static size_t encode_frame(uint8_t type, const void *payload, uint16_t len,
                           uint8_t *frame) {
    size_t n = 0;
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_encode(type, 42u, 7u, 1u, 0u,
        1234u, payload, len, frame, APP_ESPNOW_FRAME_MAX, &n));
    return n;
}

static void test_crc32_known_vector(void) {
    const uint8_t data[] = "123456789";
    TEST_ASSERT_EQUAL_UINT32(0xCBF43926u, app_crc32(data, 9));
}

static void test_crc32_incremental(void) {
    const uint8_t data[] = "offline message";
    uint32_t first = app_crc32(data, 4);
    TEST_ASSERT_EQUAL_UINT32(app_crc32(data, sizeof(data)-1),
        app_crc32_update(first, data+4, sizeof(data)-1-4));
}

static void test_header_layout(void) {
    TEST_ASSERT_EQUAL_UINT32(22u, sizeof(app_packet_header_t));
    TEST_ASSERT_EQUAL_UINT32(18u, offsetof(app_packet_header_t, packet_crc32));
    TEST_ASSERT_EQUAL_UINT32(228u, APP_MAX_PAYLOAD);
}

static void test_empty_payload(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, nullptr, 0, frame);
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL_UINT32(sizeof(app_packet_header_t), n);
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_decode(frame, n, &view));
    TEST_ASSERT_EQUAL_UINT16(0, view.header.payload_length);
}

static void test_max_payload(void) {
    uint8_t payload[APP_MAX_PAYLOAD];
    for (size_t i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)i;
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, payload, sizeof(payload), frame);
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL_UINT32(APP_ESPNOW_FRAME_MAX, n);
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_decode(frame, n, &view));
    TEST_ASSERT_EQUAL_MEMORY(payload, view.payload, sizeof(payload));
}

static void test_oversize_payload(void) {
    uint8_t payload[APP_MAX_PAYLOAD+1] = {};
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_encode(MSG_TYPE_DATA,
        1, 1, 1, 0, 0, payload, sizeof(payload), frame, sizeof(frame), &n));
}

static void test_null_payload(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_encode(MSG_TYPE_DATA,
        1, 1, 1, 0, 0, nullptr, 1, frame, sizeof(frame), &n));
}

static void test_small_output_buffer(void) {
    uint8_t frame[sizeof(app_packet_header_t)-1] = {};
    size_t n = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, app_packet_encode(MSG_TYPE_DATA,
        1, 1, 1, 0, 0, nullptr, 0, frame, sizeof(frame), &n));
}

static void test_null_encode_outputs(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_encode(MSG_TYPE_DATA,
        1, 1, 1, 0, 0, nullptr, 0, nullptr, sizeof(frame), &n));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_encode(MSG_TYPE_DATA,
        1, 1, 1, 0, 0, nullptr, 0, frame, sizeof(frame), nullptr));
}

static void test_null_decode_arguments(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, nullptr, 0, frame);
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_decode(nullptr, n, &view));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, app_packet_decode(frame, n, nullptr));
}

static void test_trailing_byte_rejected(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, nullptr, 0, frame);
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, app_packet_decode(frame, n+1, &view));
}

static void test_every_truncation_rejected(void) {
    const uint8_t payload[] = {1, 2, 3, 4, 5};
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, payload, sizeof(payload), frame);
    for (size_t prefix = 0; prefix < n; ++prefix) {
        app_packet_view_t view = {};
        TEST_ASSERT_TRUE(app_packet_decode(frame, prefix, &view) != ESP_OK);
    }
}

static void test_every_single_bit_flip_rejected(void) {
    const uint8_t payload[] = {0x00, 0xA5, 0xFF, 0x5A};
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(MSG_TYPE_DATA, payload, sizeof(payload), frame);
    for (size_t byte = 0; byte < n; ++byte) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint8_t mask = (uint8_t)(1u << bit);
            frame[byte] ^= mask;
            app_packet_view_t view = {};
            TEST_ASSERT_TRUE(app_packet_decode(frame, n, &view) != ESP_OK);
            frame[byte] ^= mask;
        }
    }
}

static void check_typed_payload(uint8_t type, const void *payload, uint16_t len) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t n = encode_frame(type, payload, len, frame);
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_decode(frame, n, &view));
    TEST_ASSERT_EQUAL_UINT8(type, view.header.type);
    TEST_ASSERT_EQUAL_UINT16(len, view.header.payload_length);
    TEST_ASSERT_EQUAL_MEMORY(payload, view.payload, len);
}

static void test_ack_payload(void) {
    app_ack_payload_t ack = {42u, 7u, MSG_TYPE_DATA, 0u};
    check_typed_payload(MSG_TYPE_ACK, &ack, sizeof(ack));
}

static void test_ping_payload(void) {
    app_ping_payload_t ping = {1u, 2u, 3u, 4u};
    check_typed_payload(MSG_TYPE_PING, &ping, sizeof(ping));
}

static void test_pong_payload(void) {
    app_ping_payload_t pong = {55u, 6u, 7u, 8u};
    check_typed_payload(MSG_TYPE_PONG, &pong, sizeof(pong));
}

static void test_hello_payload(void) {
    app_hello_payload_t hello = {};
    memcpy(hello.name, "Node A", 6);
    hello.channel = 1;
    check_typed_payload(MSG_TYPE_HELLO, &hello, sizeof(hello));
}

static void test_duplicate_does_not_refresh_window(void) {
    dedup_filter_t filter = {};
    dedup_filter_init(&filter);
    TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 1u, 0u));
    for (uint32_t i = 1; i < DEDUP_WINDOW_SIZE; ++i) {
        TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 2u, i));
    }
    TEST_ASSERT_TRUE(dedup_filter_check_and_insert(&filter, 1u, 0u));
    TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 2u, DEDUP_WINDOW_SIZE));
    TEST_ASSERT_FALSE(dedup_filter_contains(&filter, 1u, 0u));
    TEST_ASSERT_TRUE(dedup_filter_contains(&filter, 2u, 1u));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_crc32_known_vector);
    RUN_TEST(test_crc32_incremental);
    RUN_TEST(test_header_layout);
    RUN_TEST(test_empty_payload);
    RUN_TEST(test_max_payload);
    RUN_TEST(test_oversize_payload);
    RUN_TEST(test_null_payload);
    RUN_TEST(test_small_output_buffer);
    RUN_TEST(test_null_encode_outputs);
    RUN_TEST(test_null_decode_arguments);
    RUN_TEST(test_trailing_byte_rejected);
    RUN_TEST(test_every_truncation_rejected);
    RUN_TEST(test_every_single_bit_flip_rejected);
    RUN_TEST(test_ack_payload);
    RUN_TEST(test_ping_payload);
    RUN_TEST(test_pong_payload);
    RUN_TEST(test_hello_payload);
    RUN_TEST(test_duplicate_does_not_refresh_window);
    return UNITY_END();
}
