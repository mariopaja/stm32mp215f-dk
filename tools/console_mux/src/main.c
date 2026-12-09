/*
 * Copyright (c) 2026 Mario Paja
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Console mux for the STM32MP215F-DK, running on a XIAO ESP32S3: reads the
 * A35 and M33 consoles on two UARTs and sends both to one USB serial port,
 * one line at a time, tagged with a timestamp and the core it came from:
 *
 *   [   1.311 M33] *** Booting Zephyr OS ...
 *
 * Ctrl-T steps through the views: both, A35 only, M33 only, both again. A
 * single-core view shows that core unchanged (as a direct terminal on its UART
 * would) and sends typed keys to it; with both shown, keys go to the core shown
 * last. Ctrl-G 1 / 2 / m pick a view directly.
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>

/* A partial line (e.g. a shell prompt) is sent after this much silence */
#define IDLE_FLUSH_MS 30
#define LINE_LEN      256
/* Ctrl-G: picocom and minicom use Ctrl-A, Zephyr's shell most other Ctrl keys */
#define MENU_KEY      0x07
/* Ctrl-T: VS Code's terminal keeps Ctrl-G for itself but passes Ctrl-T on */
#define VIEW_KEY      0x14

#define HELP                                                                                       \
	"Ctrl-T: next view (both, A35, M33), Ctrl-G 1: A35 only, Ctrl-G 2: M33 only, Ctrl-G m: "   \
	"both, Ctrl-G z: zero clock, Ctrl-G s: status, Ctrl-G Ctrl-G / Ctrl-T: send that key"

struct core {
	const char *name;
	const struct device *uart;
	struct ring_buf rx;
	uint8_t rx_mem[2048];
	char line[LINE_LEN];
	size_t len;
	int64_t line_start; /* uptime of the first byte in line[] */
	int64_t last_rx;
	bool ready;
	uint32_t bytes_in;  /* received from the core */
	uint32_t bytes_out; /* typed to the core */
};

static struct core cores[] = {
	{.name = "A35", .uart = DEVICE_DT_GET(DT_ALIAS(a35_console))},
	{.name = "M33", .uart = DEVICE_DT_GET(DT_ALIAS(m33_console))},
};

static const struct device *const host = DEVICE_DT_GET(DT_NODELABEL(usb_serial));
RING_BUF_DECLARE(host_tx, 8192);
RING_BUF_DECLARE(host_rx, 256);
static K_SEM_DEFINE(wake, 0, 1);

static struct core *on_screen;          /* core whose line is still open on the host, or NULL */
static struct core *target = &cores[0]; /* where typed keys go */
static struct core *solo;               /* single-core view: only this core; NULL: both */
static int64_t t0;

static void core_isr(const struct device *dev, void *user_data)
{
	struct core *c = user_data;
	uint8_t buf[64];
	int n;

	uart_irq_update(dev);
	if (!uart_irq_rx_ready(dev)) {
		return;
	}
	while ((n = uart_fifo_read(dev, buf, sizeof(buf))) > 0) {
		ring_buf_put(&c->rx, buf, n);
		c->bytes_in += n;
	}
	k_sem_give(&wake);
}

static void host_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	uart_irq_update(dev);

	if (uart_irq_rx_ready(dev)) {
		uint8_t buf[64];
		int n;

		while ((n = uart_fifo_read(dev, buf, sizeof(buf))) > 0) {
			ring_buf_put(&host_rx, buf, n);
		}
		k_sem_give(&wake);
	}

	if (uart_irq_tx_ready(dev)) {
		uint8_t *data;
		uint32_t n = ring_buf_get_ptr(&host_tx, &data, 0);

		if (n == 0) {
			uart_irq_tx_disable(dev);
		} else {
			/* not inside MIN()/MAX(): they evaluate their arguments twice */
			int sent = uart_fifo_fill(dev, data, MIN(n, 64U));

			ring_buf_consume(&host_tx, sent > 0 ? sent : 0);
		}
	}
}

/*
 * Never blocks. With no terminal open the buffer fills up: then the backlog is
 * dropped, so a terminal opened later starts with recent output, not stale.
 */
static void host_write(const void *data, size_t len)
{
	if (ring_buf_space_get(&host_tx) < len) {
		unsigned int key = irq_lock();

		ring_buf_reset(&host_tx);
		irq_unlock(key);
	}
	ring_buf_put(&host_tx, data, len);
	uart_irq_tx_enable(host);
}

static void host_puts(const char *s)
{
	host_write(s, strlen(s));
}

/* Closes the open line of a core so the next output starts on a line of its own */
static void close_line(void)
{
	if (on_screen != NULL) {
		host_puts("\r\n");
		on_screen = NULL;
	}
}

static void mux_msg(const char *msg)
{
	close_line();
	host_puts("[mux] ");
	host_puts(msg);
	host_puts("\r\n");
}

static void send_line(struct core *c, bool eol)
{
	if (on_screen != c) {
		char tag[32];
		uint32_t ms = (uint32_t)MAX(c->line_start - t0, 0);

		close_line();
		snprintf(tag, sizeof(tag), "[%4u.%03u %s] ", (unsigned int)(ms / 1000U),
			 (unsigned int)(ms % 1000U), c->name);
		host_puts(tag);
	}
	host_write(c->line, c->len);
	c->len = 0;

	if (eol) {
		host_puts("\r\n");
		on_screen = NULL;
	} else {
		on_screen = c;
	}
}

static void core_poll(struct core *c, int64_t now)
{
	uint8_t buf[64];
	uint32_t n;

	while ((n = ring_buf_get(&c->rx, buf, sizeof(buf))) > 0) {
		if (solo != NULL) {
			/* single-core view: that core unchanged, the other one dropped */
			if (c == solo) {
				host_write(buf, n);
				on_screen = (buf[n - 1] == '\n') ? NULL : c;
			}
			continue;
		}

		c->last_rx = now;
		for (uint32_t i = 0; i < n; i++) {
			char ch = buf[i];

			if (c->len == 0) {
				c->line_start = now;
			}
			if (ch == '\n') {
				send_line(c, true);
			} else if (ch != '\r' && ch != '\0') {
				/* CR: each line gets one CRLF; NUL: noise with the board off */
				c->line[c->len++] = ch;
				if (c->len == sizeof(c->line)) {
					send_line(c, false);
				}
			}
		}
	}

	if (c->len > 0 && now - c->last_rx >= IDLE_FLUSH_MS) {
		send_line(c, false);
	}
}

static void send_key(uint8_t ch)
{
	uart_poll_out(target->uart, ch);
	target->bytes_out++;
}

/* view: one core, or NULL for both */
static void set_view(struct core *view)
{
	char msg[64];

	/* send what the both-cores view still holds before switching */
	for (size_t i = 0; i < ARRAY_SIZE(cores); i++) {
		if (cores[i].len > 0) {
			send_line(&cores[i], false);
		}
	}

	solo = view;
	if (view != NULL) {
		target = view;
		snprintf(msg, sizeof(msg), "view: %s only, keys go to it", view->name);
	} else {
		snprintf(msg, sizeof(msg), "view: both cores, keys go to %s", target->name);
	}
	mux_msg(msg);
}

/* both -> A35 -> M33 -> both */
static void next_view(void)
{
	if (solo == NULL) {
		set_view(&cores[0]);
	} else if (solo == &cores[0]) {
		set_view(&cores[1]);
	} else {
		set_view(NULL);
	}
}

static void status(void)
{
	char msg[64];

	snprintf(msg, sizeof(msg), "view: %s", solo != NULL ? solo->name : "both cores");
	mux_msg(msg);
	for (size_t i = 0; i < ARRAY_SIZE(cores); i++) {
		const struct core *c = &cores[i];

		snprintf(msg, sizeof(msg), "%s: UART %s, %u bytes in, %u typed%s", c->name,
			 c->ready ? "ready" : "NOT READY", (unsigned int)c->bytes_in,
			 (unsigned int)c->bytes_out, c == target ? " (keys go here)" : "");
		mux_msg(msg);
	}
}

static void host_poll(void)
{
	static bool menu;
	uint8_t ch;

	while (ring_buf_get(&host_rx, &ch, 1) == 1) {
		if (!menu) {
			if (ch == MENU_KEY) {
				menu = true;
			} else if (ch == VIEW_KEY) {
				next_view();
			} else {
				send_key(ch);
			}
			continue;
		}

		menu = false;
		switch (ch) {
		case '1':
		case '2':
			set_view(&cores[ch - '1']);
			break;
		case 'm':
			set_view(NULL);
			break;
		case 'z':
			t0 = k_uptime_get();
			mux_msg("clock zeroed");
			break;
		case 's':
			status();
			break;
		case MENU_KEY:
		case VIEW_KEY:
			send_key(ch);
			break;
		default:
			mux_msg(HELP);
			break;
		}
	}
}

int main(void)
{
	t0 = k_uptime_get();

	uart_irq_callback_set(host, host_isr);
	uart_irq_rx_enable(host);

	for (size_t i = 0; i < ARRAY_SIZE(cores); i++) {
		struct core *c = &cores[i];

		c->ready = device_is_ready(c->uart);
		if (!c->ready) {
			continue;
		}
		ring_buf_init(&c->rx, sizeof(c->rx_mem), c->rx_mem);
		uart_irq_callback_user_data_set(c->uart, core_isr, c);
		uart_irq_rx_enable(c->uart);
	}

	for (;;) {
		/* also wakes up idle, to send partial lines */
		k_sem_take(&wake, K_MSEC(IDLE_FLUSH_MS));

		int64_t now = k_uptime_get();

		host_poll();
		for (size_t i = 0; i < ARRAY_SIZE(cores); i++) {
			core_poll(&cores[i], now);
		}
	}

	return 0;
}
