#include "ppg_app.h"
#include "ppg_platform.h"
#include "ppg_protocol.h"
#include "maxm86161.h"
#include <string.h>

enum { IDLE, CONFIGURING, STARTING, STREAMING, STOPPING, RECOVERING, ERROR };
enum { OK, BAD_COMMAND, BAD_LENGTH, BAD_VALUE, BUSY, NOT_READY, I2C_ERROR,
       QUEUE_FULL, ID_CONFLICT, SESSION_MISMATCH, CONFIG_MISMATCH,
       INTERNAL_ERROR, TIMEOUT };
enum { PING=0x01, GET_INFO=0x02, GET_STATUS=0x03, GET_CONFIG=0x04,
       SET_CONFIG=0x10, START=0x20, STOP=0x21, CLEAR_STATS=0x30 };
enum { BOOT=1, SENSOR_RESTART=2, FATAL=3 };
enum { TX_NONE, TX_DATA, TX_CONTROL };
enum { AFTER_NONE, AFTER_START, AFTER_RESTART };
enum { FLAG_FIFO=1, FLAG_I2C=2, FLAG_DROP=4, FLAG_RESTART=8 };

typedef struct {
    uint32_t created, sensor_lost, dropped, i2c_errors, restarts;
    uint16_t fifo_high;
    uint8_t queue_high;
    bool loss_lower_bound;
} counters_t;
typedef struct {
    uint8_t wire[PPG_MAX_DATA_WIRE];
    uint16_t seq;
    uint8_t len, items;
} data_slot_t;

static struct {
    uint8_t state, last_error, pending_flags;
    bool configured, sent_any, stop_unknown, uart_failed;
    uint8_t config[12];
    uint32_t config_id, session_id, epoch, sent_packets, stop_discarded;
    uint16_t next_seq, last_sent;
    counters_t total, session;
    data_slot_t queue[4];
    uint8_t queue_head, queue_count, in_flight, after_control;
    uint32_t tx_started, next_poll, stop_started;
    uint8_t control[PPG_MAX_CONTROL_WIRE], control_len;
    bool control_ready;
    uint8_t rx[64], rx_len;
    bool rx_discard;
    uint32_t rx_errors, platform_rx_errors;
    uint8_t cached_request[60], cached_response[PPG_MAX_CONTROL_WIRE];
    uint8_t cached_request_len, cached_response_len;
    uint16_t cached_id;
    /* STOP 처리 중에도 마지막 완료 캐시를 보존한다. */
    uint8_t stop_request[60], stop_request_len;
    uint16_t stop_id;
    bool stop_pending;
    uint8_t stop_summary[24];
} app;

static void add(uint32_t *value, uint32_t amount)
{
    *value = (UINT32_MAX - *value < amount) ? UINT32_MAX : *value + amount;
}

static void summary(void)
{
    memset(app.stop_summary, 0, sizeof(app.stop_summary));
    ppg_put_u32(app.stop_summary, app.session_id);
    ppg_put_u16(app.stop_summary+4, app.sent_any ? app.last_sent : UINT16_MAX);
    ppg_put_u16(app.stop_summary+6,
                (uint16_t)((app.sent_any ? 0u : 1u) | (app.stop_unknown ? 2u : 0u)));
    ppg_put_u32(app.stop_summary+8, app.sent_packets);
    ppg_put_u32(app.stop_summary+12, app.session.sensor_lost);
    ppg_put_u32(app.stop_summary+16, app.session.dropped);
    ppg_put_u32(app.stop_summary+20, app.stop_unknown ? UINT32_MAX : app.stop_discarded);
}

static void control(uint8_t type, uint16_t id, uint8_t opcode, uint8_t result,
                    const uint8_t *payload, uint8_t len)
{
    app.control_len = (uint8_t)ppg_control_encode(type, id, platform_millis(),
        opcode, result, payload, len, app.control, sizeof(app.control));
    app.control_ready = app.control_len != 0u;
}

static void response(const ppg_request_t *req, uint8_t result,
                     const uint8_t *payload, uint8_t len, bool cache)
{
    control(PPG_TYPE_RESPONSE, req->id, req->opcode, result, payload, len);
    if (cache && app.control_ready) {
        memcpy(app.cached_request, req->decoded, req->decoded_len);
        app.cached_request_len = (uint8_t)req->decoded_len;
        memcpy(app.cached_response, app.control, app.control_len);
        app.cached_response_len = app.control_len;
        app.cached_id = req->id;
    }
}

static void event(uint8_t code, uint8_t reason)
{
    uint8_t payload[12] = {0};
    if (code == BOOT) {
        payload[0] = reason;
        ppg_put_u32(payload+4, platform_millis());
        control(PPG_TYPE_EVENT, 0, code, 0, payload, 8);
    } else {
        ppg_put_u32(payload, app.session_id);
        ppg_put_u32(payload+4, app.epoch);
        payload[8] = reason;
        control(PPG_TYPE_EVENT, 0, code, 0, payload, 12);
    }
}

static void fatal(uint8_t reason)
{
    platform_sensor_power(false);
    app.configured = false;
    app.state = ERROR;
    app.last_error = reason;
    app.after_control = AFTER_NONE;
    event(FATAL, reason);
}

static void service_tx(void)
{
    uint32_t now = platform_millis();
    if (platform_uart_tx_busy()) {
        if (app.in_flight != TX_NONE && (uint32_t)(now-app.tx_started) > 100u) {
            /* DMA/USART 고착 시 LED를 끄고 IWDG가 장치를 재기동하게 한다. */
            platform_sensor_power(false);
            app.uart_failed = true;
            app.state = ERROR;
            app.last_error = TIMEOUT;
        }
        return;
    }
    if (app.in_flight == TX_DATA) {
        data_slot_t *slot = &app.queue[app.queue_head];
        app.last_sent = slot->seq;
        app.sent_any = true;
        add(&app.sent_packets, 1);
        app.queue_head = (uint8_t)((app.queue_head+1u)%4u);
        --app.queue_count;
    } else if (app.in_flight == TX_CONTROL) {
        uint8_t action = app.after_control;
        app.after_control = AFTER_NONE;
        app.in_flight = TX_NONE;
        if (action == AFTER_START || action == AFTER_RESTART) {
            /* UART TC 완료 뒤에만 센서를 켠다. */
            if (!maxm_start()) {
                add(&app.total.i2c_errors, 1);
                add(&app.session.i2c_errors, 1);
                fatal(I2C_ERROR);
            } else {
                app.state = STREAMING;
                app.next_poll = platform_millis()+5u;
            }
        }
    }
    app.in_flight = TX_NONE;
    if (app.uart_failed) return;
    if (app.control_ready) {
        if (platform_uart_send(app.control, app.control_len)) {
            app.control_ready = false;
            app.in_flight = TX_CONTROL;
            app.tx_started = platform_millis();
        }
    } else if (app.queue_count != 0u) {
        data_slot_t *slot = &app.queue[app.queue_head];
        if (platform_uart_send(slot->wire, slot->len)) {
            app.in_flight = TX_DATA;
            app.tx_started = platform_millis();
        }
    }
}

static void status_payload(uint8_t out[48])
{
    memset(out, 0, 48);
    out[0] = app.state;
    out[1] = (uint8_t)((app.configured ? 1u : 0u) | (app.sent_any ? 2u : 0u) |
             (app.total.loss_lower_bound ? 4u : 0u) | (app.stop_unknown ? 8u : 0u));
    out[2] = app.last_error;
    out[3] = platform_reset_reason();
    ppg_put_u32(out+4, app.epoch);
    ppg_put_u32(out+8, app.session_id);
    ppg_put_u32(out+12, app.config_id);
    ppg_put_u32(out+16, app.total.created);
    ppg_put_u32(out+20, app.total.sensor_lost);
    ppg_put_u32(out+24, app.total.dropped);
    ppg_put_u32(out+28, app.total.i2c_errors);
    ppg_put_u32(out+32, app.rx_errors);
    ppg_put_u32(out+36, app.total.restarts);
    ppg_put_u16(out+40, app.total.fifo_high);
    out[42] = app.total.queue_high;
    ppg_put_u16(out+44, app.sent_any ? app.last_sent : UINT16_MAX);
}

static void finish_stop(uint8_t result)
{
    ppg_request_t req;
    summary();
    req.id = app.stop_id;
    req.opcode = STOP;
    req.payload_len = 4;
    req.payload = app.stop_request+10;
    req.decoded = app.stop_request;
    req.decoded_len = app.stop_request_len;
    app.stop_pending = false;
    app.state = (result == OK) ? IDLE : ERROR;
    if (result != OK) {
        app.last_error = result;
        app.configured = false;
    }
    response(&req, result, result == OK ? app.stop_summary : NULL,
              result == OK ? 24u : 0u, true);
}

static void dispatch(const ppg_request_t *req)
{
    uint8_t out[48] = {0};
    uint8_t expected;
    if (app.stop_pending) {
        if (req->id == app.stop_id) {
            if (req->decoded_len != app.stop_request_len ||
                memcmp(req->decoded, app.stop_request, req->decoded_len) != 0)
                response(req, ID_CONFLICT, NULL, 0, false);
        } else response(req, BUSY, NULL, 0, false);
        return;
    }
    if (req->id == app.cached_id && app.cached_request_len != 0u) {
        if (req->decoded_len == app.cached_request_len &&
            memcmp(req->decoded, app.cached_request, req->decoded_len) == 0) {
            memcpy(app.control, app.cached_response, app.cached_response_len);
            app.control_len = app.cached_response_len;
            app.control_ready = true;
        } else response(req, ID_CONFLICT, NULL, 0, false);
        return;
    }
    if (app.state == STARTING) {
        response(req, BUSY, NULL, 0, false);
        return;
    }
    switch (req->opcode) {
    case PING: case START: case STOP: expected=4; break;
    case GET_INFO: case GET_STATUS: case GET_CONFIG: case CLEAR_STATS: expected=0; break;
    case SET_CONFIG: expected=12; break;
    default: response(req, BAD_COMMAND, NULL, 0, true); return;
    }
    if (req->payload_len != expected) {
        response(req, BAD_LENGTH, NULL, 0, true); return;
    }
    switch (req->opcode) {
    case PING:
        response(req, OK, req->payload, 4, true); break;
    case GET_INFO:
        out[0]=1; out[1]=0; out[2]=7; out[3]=32; out[4]=48;
        out[5]=maxm_profile_mask();
        ppg_put_u32(out+8, 250000u);
        ppg_put_u32(out+12, 20261101u);
        memcpy(out+16, "ppg-fw-0.1.0", 12);
        response(req, OK, out, 32, true); break;
    case GET_STATUS:
        status_payload(out); response(req, OK, out, 48, true); break;
    case GET_CONFIG:
        if (app.state == CONFIGURING) response(req, BUSY, NULL, 0, true);
        else if (!app.configured) response(req, NOT_READY, NULL, 0, true);
        else {
            ppg_put_u32(out, app.config_id); memcpy(out+4, app.config, 12);
            response(req, OK, out, 16, true);
        }
        break;
    case SET_CONFIG:
        if (app.state != IDLE) { response(req, BUSY, NULL, 0, true); break; }
        if (!maxm_config_valid(req->payload)) {
            response(req, BAD_VALUE, NULL, 0, true); break;
        }
        app.state = CONFIGURING;
        if ((!app.configured && !maxm_probe()) || !maxm_apply(req->payload)) {
            add(&app.total.i2c_errors, 1);
            app.last_error = I2C_ERROR;
            if (app.configured && maxm_apply(app.config)) app.state = IDLE;
            else {
                platform_sensor_power(false);
                app.configured = false; app.state = ERROR;
            }
            response(req, I2C_ERROR, NULL, 0, true); break;
        }
        memcpy(app.config, req->payload, 12);
        ++app.config_id;
        if (app.config_id == 0u) ++app.config_id;
        app.configured = true; app.state = IDLE; app.last_error = OK;
        ppg_put_u32(out, app.config_id); memcpy(out+4, app.config, 12);
        response(req, OK, out, 16, true); break;
    case START:
        if (app.state != IDLE) { response(req, BUSY, NULL, 0, true); break; }
        if (!app.configured) { response(req, NOT_READY, NULL, 0, true); break; }
        if (ppg_get_u32(req->payload) != app.config_id) {
            response(req, CONFIG_MISMATCH, NULL, 0, true); break;
        }
        if (!maxm_apply(app.config)) {
            add(&app.total.i2c_errors, 1);
            app.configured = false; app.state = ERROR; app.last_error=I2C_ERROR;
            platform_sensor_power(false);
            response(req, I2C_ERROR, NULL, 0, true); break;
        }
        ++app.session_id;
        if (app.session_id == 0u) ++app.session_id;
        app.epoch=0; app.next_seq=0; app.last_sent=UINT16_MAX;
        app.sent_packets=0; app.sent_any=false; app.stop_unknown=false;
        app.stop_discarded=0; app.pending_flags=0;
        memset(&app.session, 0, sizeof(app.session));
        app.state=STARTING;
        ppg_put_u32(out, app.session_id); ppg_put_u32(out+4, app.config_id);
        out[8]=app.config[1];
        response(req, OK, out, 12, true);
        app.after_control=AFTER_START;
        break;
    case STOP:
        if (ppg_get_u32(req->payload) != app.session_id) {
            response(req, SESSION_MISMATCH, NULL, 0, true); break;
        }
        if (app.state == IDLE) {
            response(req, OK, app.stop_summary, 24, true); break;
        }
        if (app.state != STREAMING && app.state != RECOVERING && app.state != ERROR) {
            response(req, BUSY, NULL, 0, true); break;
        }
        if (app.state == ERROR) app.configured=false;
        app.after_control=AFTER_NONE;
        app.stop_started=platform_millis();
        app.state=STOPPING; app.stop_pending=true; app.stop_id=req->id;
        memcpy(app.stop_request, req->decoded, req->decoded_len);
        app.stop_request_len=(uint8_t)req->decoded_len;
        if (!maxm_stop(&app.stop_discarded)) {
            platform_sensor_power(false);
            app.configured=false; app.stop_unknown=true;
            add(&app.total.i2c_errors, 1);
            add(&app.session.i2c_errors, 1);
        }
        break;
    case CLEAR_STATS:
        if (app.state != IDLE) response(req, BUSY, NULL, 0, true);
        else {
            memset(&app.total, 0, sizeof(app.total)); app.rx_errors=0;
            app.platform_rx_errors=platform_uart_rx_errors();
            response(req, OK, NULL, 0, true);
        }
        break;
    default: break;
    }
}

static void service_rx(void)
{
    uint8_t byte;
    unsigned budget=64;
    uint32_t errors=platform_uart_rx_errors();
    if (errors != app.platform_rx_errors) {
        add(&app.rx_errors, (uint32_t)(errors-app.platform_rx_errors));
        app.platform_rx_errors=errors;
        app.rx_discard=true; app.rx_len=0;
    }
    /* 제어 DMA가 참조하는 버퍼는 송신 완료까지 수정하지 않는다. */
    if (app.control_ready || app.in_flight == TX_CONTROL) return;
    while (budget-- != 0u && platform_uart_rx_pop(&byte)) {
        if (byte == 0u) {
            if (!app.rx_discard && app.rx_len != 0u) {
                ppg_request_t req;
                if (ppg_request_decode(app.rx, app.rx_len, &req)) dispatch(&req);
                else add(&app.rx_errors, 1);
            }
            app.rx_len=0; app.rx_discard=false;
            if (app.control_ready) break;
        } else if (!app.rx_discard) {
            if (app.rx_len >= 61u) {
                add(&app.rx_errors, 1); app.rx_len=0; app.rx_discard=true;
            } else app.rx[app.rx_len++]=byte;
        }
    }
}

static void collect(void)
{
    uint8_t raw[96], count, ovf, level;
    uint32_t now=platform_millis();
    if (app.state != STREAMING || (int32_t)(now-app.next_poll) < 0) return;
    app.next_poll=now+5u;
    /* FIFO 전체를 한 번에 비워도 UART DMA는 계속 진행한다. */
    for (unsigned burst=0; burst<4; ++burst) {
        if (!maxm_read_fifo(raw, &count, &ovf, &level)) {
            add(&app.total.i2c_errors, 1); add(&app.session.i2c_errors, 1);
            app.pending_flags |= FLAG_I2C;
            app.total.loss_lower_bound=true; app.session.loss_lower_bound=true;
            app.last_error=I2C_ERROR; app.state=RECOVERING;
            return;
        }
        if (level > app.total.fifo_high) app.total.fifo_high=level;
        if (level > app.session.fifo_high) app.session.fifo_high=level;
        if (count == 0u) return;
        if (ovf != 0u) {
            add(&app.total.sensor_lost, ovf); add(&app.session.sensor_lost, ovf);
            app.pending_flags |= FLAG_FIFO;
            if (ovf == 127u) {
                app.total.loss_lower_bound=true; app.session.loss_lower_bound=true;
            }
        }
        uint16_t seq=app.next_seq++;
        add(&app.total.created, 1); add(&app.session.created, 1);
        /* I2C 대기 중 완료된 UART 슬롯을 먼저 회수한다. */
        service_tx();
        if (app.queue_count == 4u) {
            add(&app.total.dropped, count); add(&app.session.dropped, count);
            app.pending_flags |= FLAG_DROP;
        } else {
            uint8_t tail=(uint8_t)((app.queue_head+app.queue_count)%4u);
            data_slot_t *slot=&app.queue[tail];
            slot->len=(uint8_t)ppg_data_encode(seq, now, count, ovf, app.pending_flags,
                                              raw, slot->wire, sizeof(slot->wire));
            slot->items=count; slot->seq=seq;
            app.pending_flags=0;
            ++app.queue_count;
            if (app.queue_count > app.total.queue_high) app.total.queue_high=app.queue_count;
            if (app.queue_count > app.session.queue_high) app.session.queue_high=app.queue_count;
            service_tx();
        }
        if (count < 32u) return;
    }
}

static void service_state(void)
{
    if (app.control_ready || app.in_flight == TX_CONTROL) return;
    if (app.stop_pending) {
        if (app.queue_count == 0u && app.in_flight == TX_NONE) finish_stop(OK);
        else if ((uint32_t)(platform_millis()-app.stop_started) > 500u) {
            /* 송신 중인 프레임은 잘라 보내지 않는다. 정상 큐는 18ms 이내 배출된다. */
            platform_sensor_power(false);
            app.uart_failed=true;
            app.configured=false; app.state=ERROR; app.last_error=TIMEOUT;
        }
    } else if (app.state == RECOVERING && app.queue_count == 0u && app.in_flight == TX_NONE) {
        if (!maxm_recover(app.config)) { fatal(I2C_ERROR); return; }
        ++app.epoch;
        add(&app.total.restarts, 1); add(&app.session.restarts, 1);
        app.pending_flags |= FLAG_RESTART;
        event(SENSOR_RESTART, I2C_ERROR);
        app.after_control=AFTER_RESTART;
    }
}

void ppg_app_init(void)
{
    memset(&app, 0, sizeof(app));
    app.state=IDLE; app.last_sent=UINT16_MAX;
    app.platform_rx_errors=platform_uart_rx_errors();
    if (!maxm_probe()) {
        app.last_error=I2C_ERROR;
        add(&app.total.i2c_errors, 1);
        platform_sensor_power(false);
    }
    summary();
    event(BOOT, platform_reset_reason());
}

void ppg_app_step(void)
{
    service_tx();
    if (app.uart_failed) return;
    service_rx();
    service_state();
    collect();
    service_tx();
    /* IDLE/ERROR도 유효한 대기 상태다. I2C는 유한 대기, UART는 100ms 감시한다. */
    if (!app.uart_failed) platform_watchdog_feed();
}
