/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TEST_REPLAY_INPUT_FIXTURE_H
#define SKR_TEST_REPLAY_INPUT_FIXTURE_H
#include <linux/input.h>
#define TEST_INPUT0 "/skrillex-test-input/0"
#define TEST_INPUT1 "/skrillex-test-input/1"
extern unsigned input_test_open_calls, input_test_poll_calls, input_test_last_wait;
extern int input_test_init_error, input_test_read_error, input_test_poll_error, input_test_poll_hup;
extern int input_test_fd[2];
void input_test_events(unsigned index, const struct input_event *events, unsigned count);
void input_test_cleanup(void);
#endif
