#include <unity.h>

#include "packet_codec.h"
#include "dedup_filter.h"

// The native target exercises the same platform-independent protocol sources
// that are compiled into the ESP-IDF firmware.
#include "../../embedded/src/protocol/packet_codec.cpp"
#include "../../embedded/src/protocol/dedup_filter.cpp"

static void test_packet_round_trip(void) {
    const char payload[] = "offline message";
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t frame_len = 0;
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_encode(MSG_TYPE_DATA, 0x12345678u,
                                               17u, 2u, 0u, 9876u, payload,
                                               sizeof(payload), frame,
                                               sizeof(frame), &frame_len));

    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_decode(frame, frame_len, &view));
    TEST_ASSERT_EQUAL_UINT32(0x12345678u, view.header.msg_id);
    TEST_ASSERT_EQUAL_UINT16(17u, view.header.sequence);
    TEST_ASSERT_EQUAL_UINT8(2u, view.header.sender_id);
    TEST_ASSERT_EQUAL_UINT16(sizeof(payload), view.header.payload_length);
    TEST_ASSERT_EQUAL_MEMORY(payload, view.payload, sizeof(payload));
}

static void test_packet_rejects_corrupted_payload(void) {
    const char payload[] = "payload";
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t frame_len = 0;
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_encode(MSG_TYPE_DATA, 7u, 1u, 1u,
                                               0u, 10u, payload,
                                               sizeof(payload), frame,
                                               sizeof(frame), &frame_len));
    frame[sizeof(app_packet_header_t)] ^= 0x01u;

    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC,
                      app_packet_decode(frame, frame_len, &view));
}

static void test_packet_rejects_invalid_size_and_version(void) {
    uint8_t frame[APP_ESPNOW_FRAME_MAX] = {};
    size_t frame_len = 0;
    app_packet_view_t view = {};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      app_packet_decode(frame, sizeof(app_packet_header_t) - 1,
                                        &view));

    const char payload[] = "x";
    TEST_ASSERT_EQUAL(ESP_OK, app_packet_encode(MSG_TYPE_DATA, 9u, 2u, 1u,
                                               0u, 11u, payload,
                                               sizeof(payload), frame,
                                               sizeof(frame), &frame_len));
    app_packet_header_t *header = (app_packet_header_t *)frame;
    header->version++;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE,
                      app_packet_decode(frame, frame_len, &view));
}

static void test_dedup_filter_scopes_ids_by_sender(void) {
    dedup_filter_t filter = {};
    dedup_filter_init(&filter);
    TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 1u, 42u));
    TEST_ASSERT_TRUE(dedup_filter_check_and_insert(&filter, 1u, 42u));
    TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 2u, 42u));
    TEST_ASSERT_TRUE(dedup_filter_contains(&filter, 2u, 42u));
}

static void test_dedup_filter_evicts_oldest_entry(void) {
    dedup_filter_t filter = {};
    dedup_filter_init(&filter);
    for (uint32_t id = 0; id < DEDUP_WINDOW_SIZE; ++id) {
        TEST_ASSERT_FALSE(dedup_filter_check_and_insert(&filter, 1u, id));
    }
    TEST_ASSERT_TRUE(dedup_filter_contains(&filter, 1u, 0u));
    TEST_ASSERT_FALSE(dedup_filter_check_and_insert(
        &filter, 1u, DEDUP_WINDOW_SIZE));
    TEST_ASSERT_FALSE(dedup_filter_contains(&filter, 1u, 0u));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_packet_round_trip);
    RUN_TEST(test_packet_rejects_corrupted_payload);
    RUN_TEST(test_packet_rejects_invalid_size_and_version);
    RUN_TEST(test_dedup_filter_scopes_ids_by_sender);
    RUN_TEST(test_dedup_filter_evicts_oldest_entry);
    return UNITY_END();
}
