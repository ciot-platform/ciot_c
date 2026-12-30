/**
 * @file main.c
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-04-28
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#include <stdio.h>
#include "unity.h"
#include "ciot_custom_config.h"
#include "ciot.h"

void test_ciot_decoder_s();
void test_ciot_decoder_slip();
void test_ciot_starter();
void test_ciot_crypt();
void test_ciot_dfu_nrf();

void test_ciot_sys_info_identifies_build(void);

// HTTP client integration tests
void test_ciot_http_client_post_with_headers(void);
void test_ciot_http_client_non_2xx_and_reuse(void);
void test_ciot_http_client_truncation_and_reuse(void);
void test_ciot_http_client_timeout_and_limits(void);
void test_ciot_http_client_rejects_crlf_injection(void);
void test_ciot_http_client_chunked_response(void);
void test_ciot_http_client_chunked_overflow(void);
void test_ciot_http_client_status_metadata_reset(void);
void test_ciot_http_client_core_sync_commands_reply(void);
void test_ciot_http_client_refused_is_connection(void);
void test_ciot_http_client_dns_failure_is_connection(void);
void test_ciot_http_client_drop_before_response_is_connection(void);
void test_ciot_http_client_reset_before_response_is_connection(void);
void test_ciot_http_client_short_body_keeps_status(void);
void test_ciot_http_client_stalled_body_keeps_status(void);
void test_ciot_http_client_503_is_done(void);
void test_ciot_http_client_close_delimited_body_is_done(void);
void test_ciot_http_client_close_delimited_stall_keeps_status(void);
void test_ciot_http_client_partial_headers_have_no_status(void);
void test_ciot_http_client_reset_during_upload_is_connection(void);

// Queue regression tests
void test_ciot_queue_starting_discards_unexpected_event_and_continues(void);
void test_ciot_queue_custom_msg_handler_error_does_not_leave_dead_item(void);
void test_ciot_iface_metadata_is_bounded_by_generated_capacity(void);
void test_ciot_iface_failed_request_releases_target_iface(void);
void test_ciot_iface_event_buf_keeps_event_while_other_iface_delivers(void);
void test_ciot_iface_event_buf_shared_without_own_buffer(void);
void test_ciot_iface_event_buf_alloc_once(void);
void test_ciot_http_server_rebind_releases_previous_listener(void);
void test_ciot_http_server_status_follows_start_and_stop(void);
void test_ciot_http_server_busy_core_answers_503(void);
void test_ciot_http_server_rejected_keeps_connection_usable(void);

// Core busy tests
#if CIOT_CONFIG_DIRECT_MSG == 1
void test_ciot_busy_device_data_does_not_take_receiver(void);
void test_ciot_busy_device_data_reaches_app_while_busy(void);
void test_ciot_busy_device_data_leaves_receiver_untouched(void);
void test_ciot_busy_custom_msg_reaches_app_while_busy(void);
void test_ciot_busy_device_data_takes_receiver_when_direct_in_use(void);
#else
void test_ciot_busy_device_data_takes_receiver_by_default(void);
void test_ciot_busy_device_data_dropped_while_busy_by_default(void);
#endif
void test_ciot_busy_corrupt_msg_dropped(void);
void test_ciot_busy_custom_error_carries_iface_id(void);
void test_ciot_busy_custom_error_keeps_pending_request(void);
void test_ciot_busy_request_still_rejected_while_busy(void);
void test_ciot_busy_answer_to_pending_request_takes_receiver(void);
void test_ciot_pending_event_sync_ack_answers_request(void);
void test_ciot_pending_event_sync_ack_answers_same_iface_request(void);
void test_ciot_pending_event_other_iface_does_not_overwrite_ack(void);
void test_ciot_pending_event_async_ack_does_not_block_core(void);
void test_ciot_app_events_without_handler_keep_pending_ack(void);
#if CIOT_CONFIG_EVENT_SLOT == 1
void test_ciot_event_slot_ack_does_not_make_core_busy(void);
void test_ciot_event_slot_request_after_ack_is_taken(void);
void test_ciot_event_slot_ack_kept_while_busy(void);
void test_ciot_event_slot_in_use_takes_receiver(void);
#endif

// WiFi Multi tests
void test_ciot_wifi_multi_new_with_injected_wifi(void);
void test_ciot_wifi_multi_new_creates_internal_wifi(void);
void test_ciot_wifi_multi_init_null_check(void);
void test_ciot_wifi_multi_start_null_check(void);
void test_ciot_wifi_multi_stop_null_check(void);
void test_ciot_wifi_multi_task_in_idle_does_nothing(void);
void test_ciot_wifi_multi_start_requires_preconfigured_items(void);
void test_ciot_wifi_multi_start_with_single_network(void);
void test_ciot_wifi_multi_start_keeps_current_connection_when_ssid_matches(void);
void test_ciot_wifi_multi_start_with_two_networks(void);
void test_ciot_wifi_multi_start_with_invalid_initial_index(void);
void test_ciot_wifi_multi_stop(void);
void test_ciot_wifi_multi_next_rotates_to_next_network(void);
void test_ciot_wifi_multi_next_wraps_around(void);
void test_ciot_wifi_multi_next_skips_invalid_networks(void);
void test_ciot_wifi_multi_start_schedules_next_switch_when_enabled(void);
void test_ciot_wifi_multi_task_rotates_when_switch_is_due(void);
void test_ciot_wifi_multi_task_rotates_and_returns_to_first_network(void);
void test_ciot_wifi_multi_task_retries_invalid_networks_in_rotation(void);
void test_ciot_wifi_multi_task_returns_to_previous_network_when_switch_fails(void);
void test_ciot_wifi_multi_task_does_nothing_when_schedule_disabled(void);
void test_ciot_wifi_multi_mark_invalid_by_index(void);
void test_ciot_wifi_multi_mark_active_invalid_triggers_failover(void);
void test_ciot_wifi_multi_mark_invalid_no_valid_networks_left(void);
void test_ciot_wifi_multi_reset_invalid_recovers_networks(void);
void test_ciot_wifi_multi_reset_invalid_when_no_active_network(void);
void test_ciot_wifi_multi_process_req_next(void);
void test_ciot_wifi_multi_process_req_set_invalid(void);
void test_ciot_wifi_multi_process_req_reset_invalid(void);
void test_ciot_wifi_multi_process_req_set_item_updates_ram_only(void);
void test_ciot_wifi_multi_process_req_set_item_requires_config(void);
void test_ciot_wifi_multi_get_cfg(void);
void test_ciot_wifi_multi_get_info(void);
void test_ciot_wifi_multi_start_with_no_networks(void);
void test_ciot_wifi_multi_next_with_no_networks(void);
void test_ciot_wifi_multi_start_failover_when_first_network_sends_stopped_event(void);
void test_ciot_wifi_multi_failover_succeeds_when_second_network_connects(void);
void test_ciot_wifi_multi_mark_active_invalid_triggers_failover_via_event(void);

int main(void)
{
    UNITY_BEGIN();
    
    // Original tests
    test_ciot_decoder_s();
    test_ciot_decoder_slip();
    test_ciot_starter();
    test_ciot_crypt();
    test_ciot_dfu_nrf();
    RUN_TEST(test_ciot_sys_info_identifies_build);

    // HTTP client integration tests
    RUN_TEST(test_ciot_http_client_post_with_headers);
    RUN_TEST(test_ciot_http_client_non_2xx_and_reuse);
    RUN_TEST(test_ciot_http_client_truncation_and_reuse);
    RUN_TEST(test_ciot_http_client_timeout_and_limits);
    RUN_TEST(test_ciot_http_client_rejects_crlf_injection);
    RUN_TEST(test_ciot_http_client_chunked_response);
    RUN_TEST(test_ciot_http_client_chunked_overflow);
    RUN_TEST(test_ciot_http_client_status_metadata_reset);
    RUN_TEST(test_ciot_http_client_core_sync_commands_reply);
    RUN_TEST(test_ciot_http_client_refused_is_connection);
    RUN_TEST(test_ciot_http_client_dns_failure_is_connection);
    RUN_TEST(test_ciot_http_client_drop_before_response_is_connection);
    RUN_TEST(test_ciot_http_client_reset_before_response_is_connection);
    RUN_TEST(test_ciot_http_client_short_body_keeps_status);
    RUN_TEST(test_ciot_http_client_stalled_body_keeps_status);
    RUN_TEST(test_ciot_http_client_503_is_done);
    RUN_TEST(test_ciot_http_client_close_delimited_body_is_done);
    RUN_TEST(test_ciot_http_client_close_delimited_stall_keeps_status);
    RUN_TEST(test_ciot_http_client_partial_headers_have_no_status);
    RUN_TEST(test_ciot_http_client_reset_during_upload_is_connection);

    // Queue regression tests
    RUN_TEST(test_ciot_queue_starting_discards_unexpected_event_and_continues);
    RUN_TEST(test_ciot_queue_custom_msg_handler_error_does_not_leave_dead_item);
    RUN_TEST(test_ciot_iface_metadata_is_bounded_by_generated_capacity);
    RUN_TEST(test_ciot_iface_failed_request_releases_target_iface);
    RUN_TEST(test_ciot_iface_event_buf_keeps_event_while_other_iface_delivers);
    RUN_TEST(test_ciot_iface_event_buf_shared_without_own_buffer);
    RUN_TEST(test_ciot_iface_event_buf_alloc_once);
    RUN_TEST(test_ciot_http_server_rebind_releases_previous_listener);
    RUN_TEST(test_ciot_http_server_status_follows_start_and_stop);
    RUN_TEST(test_ciot_http_server_busy_core_answers_503);
    RUN_TEST(test_ciot_http_server_rejected_keeps_connection_usable);

    // Core busy tests
#if CIOT_CONFIG_DIRECT_MSG == 1
    RUN_TEST(test_ciot_busy_device_data_does_not_take_receiver);
    RUN_TEST(test_ciot_busy_device_data_reaches_app_while_busy);
    RUN_TEST(test_ciot_busy_device_data_leaves_receiver_untouched);
    RUN_TEST(test_ciot_busy_custom_msg_reaches_app_while_busy);
    RUN_TEST(test_ciot_busy_device_data_takes_receiver_when_direct_in_use);
#else
    RUN_TEST(test_ciot_busy_device_data_takes_receiver_by_default);
    RUN_TEST(test_ciot_busy_device_data_dropped_while_busy_by_default);
#endif
    RUN_TEST(test_ciot_busy_corrupt_msg_dropped);
    RUN_TEST(test_ciot_busy_custom_error_carries_iface_id);
    RUN_TEST(test_ciot_busy_custom_error_keeps_pending_request);
    RUN_TEST(test_ciot_busy_request_still_rejected_while_busy);
    RUN_TEST(test_ciot_busy_answer_to_pending_request_takes_receiver);
    RUN_TEST(test_ciot_pending_event_sync_ack_answers_request);
    RUN_TEST(test_ciot_pending_event_sync_ack_answers_same_iface_request);
    RUN_TEST(test_ciot_pending_event_other_iface_does_not_overwrite_ack);
    RUN_TEST(test_ciot_pending_event_async_ack_does_not_block_core);
    RUN_TEST(test_ciot_app_events_without_handler_keep_pending_ack);
#if CIOT_CONFIG_EVENT_SLOT == 1
    RUN_TEST(test_ciot_event_slot_ack_does_not_make_core_busy);
    RUN_TEST(test_ciot_event_slot_request_after_ack_is_taken);
    RUN_TEST(test_ciot_event_slot_ack_kept_while_busy);
    RUN_TEST(test_ciot_event_slot_in_use_takes_receiver);
#endif

    // WiFi Multi tests
    RUN_TEST(test_ciot_wifi_multi_new_with_injected_wifi);
    RUN_TEST(test_ciot_wifi_multi_new_creates_internal_wifi);
    RUN_TEST(test_ciot_wifi_multi_init_null_check);
    RUN_TEST(test_ciot_wifi_multi_start_null_check);
    RUN_TEST(test_ciot_wifi_multi_stop_null_check);
    RUN_TEST(test_ciot_wifi_multi_task_in_idle_does_nothing);
    RUN_TEST(test_ciot_wifi_multi_start_requires_preconfigured_items);
    RUN_TEST(test_ciot_wifi_multi_start_with_single_network);
    RUN_TEST(test_ciot_wifi_multi_start_keeps_current_connection_when_ssid_matches);
    RUN_TEST(test_ciot_wifi_multi_start_with_two_networks);
    RUN_TEST(test_ciot_wifi_multi_start_with_invalid_initial_index);
    RUN_TEST(test_ciot_wifi_multi_stop);
    RUN_TEST(test_ciot_wifi_multi_next_rotates_to_next_network);
    RUN_TEST(test_ciot_wifi_multi_next_wraps_around);
    RUN_TEST(test_ciot_wifi_multi_next_skips_invalid_networks);
    RUN_TEST(test_ciot_wifi_multi_start_schedules_next_switch_when_enabled);
    RUN_TEST(test_ciot_wifi_multi_task_rotates_when_switch_is_due);
    RUN_TEST(test_ciot_wifi_multi_task_rotates_and_returns_to_first_network);
    RUN_TEST(test_ciot_wifi_multi_task_retries_invalid_networks_in_rotation);
    RUN_TEST(test_ciot_wifi_multi_task_returns_to_previous_network_when_switch_fails);
    RUN_TEST(test_ciot_wifi_multi_task_does_nothing_when_schedule_disabled);
    RUN_TEST(test_ciot_wifi_multi_mark_invalid_by_index);
    RUN_TEST(test_ciot_wifi_multi_mark_active_invalid_triggers_failover);
    RUN_TEST(test_ciot_wifi_multi_mark_invalid_no_valid_networks_left);
    RUN_TEST(test_ciot_wifi_multi_reset_invalid_recovers_networks);
    RUN_TEST(test_ciot_wifi_multi_reset_invalid_when_no_active_network);
    RUN_TEST(test_ciot_wifi_multi_process_req_next);
    RUN_TEST(test_ciot_wifi_multi_process_req_set_invalid);
    RUN_TEST(test_ciot_wifi_multi_process_req_reset_invalid);
    RUN_TEST(test_ciot_wifi_multi_process_req_set_item_updates_ram_only);
    RUN_TEST(test_ciot_wifi_multi_process_req_set_item_requires_config);
    RUN_TEST(test_ciot_wifi_multi_get_cfg);
    RUN_TEST(test_ciot_wifi_multi_get_info);
    RUN_TEST(test_ciot_wifi_multi_start_with_no_networks);
    RUN_TEST(test_ciot_wifi_multi_next_with_no_networks);
    RUN_TEST(test_ciot_wifi_multi_start_failover_when_first_network_sends_stopped_event);
    RUN_TEST(test_ciot_wifi_multi_failover_succeeds_when_second_network_connects);
    RUN_TEST(test_ciot_wifi_multi_mark_active_invalid_triggers_failover_via_event);
    
    return UNITY_END();
}

