#include "emount_proto.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (cond) {                                                      \
            g_pass++;                                                    \
        } else {                                                         \
            g_fail++;                                                    \
            fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__,    \
                    (msg));                                              \
        }                                                                \
    } while (0)

static void test_frame_roundtrip(void) {
    emount_frame_t tx;
    memset(&tx, 0, sizeof(tx));
    tx.msg_class = EMOUNT_CLASS_NORMAL;
    tx.seq = 0x12;
    tx.msg_id = EMOUNT_ID_BODY_CTRL;
    /* Include 0xF0 and 0x55 inside payload to verify length-based parsing */
    uint8_t sample[] = {0x00, 0xF0, 0x55, 0xAA, 0x01, 0xFF, 0x55, 0xF0};
    tx.payload_len = (uint16_t)sizeof(sample);
    memcpy(tx.payload, sample, sizeof(sample));

    uint8_t wire[EMOUNT_MAX_FRAME_LEN];
    size_t n = emount_encode(&tx, wire, sizeof(wire), EMOUNT_CK_SUM_FROM_LEN, NULL);
    CHECK(n == EMOUNT_MIN_FRAME_LEN + sizeof(sample), "encoded length matches");
    CHECK(wire[0] == EMOUNT_SOF, "starts with 0xF0");
    CHECK(wire[n - 1] == EMOUNT_EOF, "ends with 0x55");

    emount_parser_t parser;
    emount_parser_init(&parser, EMOUNT_CK_SUM_FROM_LEN, NULL);
    emount_frame_t rx;
    memset(&rx, 0, sizeof(rx));

    /* Feed leading garbage + trailing 0x00 padding */
    uint8_t stream[64];
    size_t k = 0;
    stream[k++] = 0x00;
    stream[k++] = 0x13;
    stream[k++] = 0x55;
    memcpy(&stream[k], wire, n);
    k += n;
    stream[k++] = 0x00;
    stream[k++] = 0x00;

    int got_ok = 0;
    for (size_t i = 0; i < k; i++) {
        emount_parse_status_t st = emount_parse_byte(&parser, stream[i], &rx);
        if (st == EMOUNT_PARSE_OK) {
            got_ok++;
        }
    }

    CHECK(got_ok == 1, "decoded exactly 1 frame from noisy padded stream");
    CHECK(rx.msg_class == tx.msg_class, "class preserved");
    CHECK(rx.seq == tx.seq, "seq preserved");
    CHECK(rx.msg_id == tx.msg_id, "id preserved");
    CHECK(rx.payload_len == tx.payload_len, "payload_len preserved");
    CHECK(memcmp(rx.payload, tx.payload, tx.payload_len) == 0, "payload bytes identical");
    CHECK(parser.rx_ok == 1 && parser.rx_err_ck == 0 && parser.rx_err_eof == 0,
          "parser counters clean");
}

static void test_checksum_modes_and_errors(void) {
    emount_ck_mode_t modes[] = {
        EMOUNT_CK_SUM_FROM_LEN,
        EMOUNT_CK_SUM_FROM_SOF,
        EMOUNT_CK_SUM_FROM_CLASS,
    };

    for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
        emount_frame_t tx = {0};
        tx.msg_class = EMOUNT_CLASS_INIT;
        tx.seq = (uint8_t)(m + 1);
        tx.msg_id = 0x01;
        tx.payload_len = 3;
        tx.payload[0] = 0x10;
        tx.payload[1] = 0x20;
        tx.payload[2] = 0x30;

        uint8_t wire[32];
        size_t n = emount_encode(&tx, wire, sizeof(wire), modes[m], NULL);
        CHECK(n == 12, "init frame length == 12");

        emount_parser_t p;
        emount_parser_init(&p, modes[m], NULL);
        emount_frame_t rx = {0};
        emount_parse_status_t st = EMOUNT_PARSE_IDLE;
        for (size_t i = 0; i < n; i++) {
            st = emount_parse_byte(&p, wire[i], &rx);
        }
        CHECK(st == EMOUNT_PARSE_OK, "mode roundtrip OK");

        /* Corrupt payload byte -> must fail checksum */
        wire[7] ^= 0x01U;
        for (size_t i = 0; i < n; i++) {
            st = emount_parse_byte(&p, wire[i], &rx);
        }
        CHECK(st == EMOUNT_PARSE_ERR_CHECKSUM, "corrupted byte rejected by checksum");
        CHECK(p.rx_err_ck == 1, "rx_err_ck incremented");

        /* Corrupt EOF terminator -> must fail EOF */
        wire[7] ^= 0x01U;
        wire[n - 1] = 0x54;
        for (size_t i = 0; i < n; i++) {
            st = emount_parse_byte(&p, wire[i], &rx);
        }
        CHECK(st == EMOUNT_PARSE_ERR_EOF, "corrupted EOF rejected");
        CHECK(p.rx_err_eof == 1, "rx_err_eof incremented");
    }
}

static void test_empty_payload_and_back_to_back(void) {
    emount_frame_t f1 = { .msg_class = 0x01, .seq = 1, .msg_id = 0x05, .payload_len = 0 };
    emount_frame_t f2 = { .msg_class = 0x01, .seq = 2, .msg_id = 0x06, .payload_len = 2, .payload = {0xAB, 0xCD} };

    uint8_t wire[64];
    size_t n1 = emount_encode(&f1, wire, sizeof(wire), EMOUNT_CK_SUM_FROM_LEN, NULL);
    size_t n2 = emount_encode(&f2, wire + n1, sizeof(wire) - n1, EMOUNT_CK_SUM_FROM_LEN, NULL);
    CHECK(n1 == 9 && n2 == 11, "empty + 2-byte frames encoded");

    emount_parser_t p;
    emount_parser_init(&p, EMOUNT_CK_SUM_FROM_LEN, NULL);
    emount_frame_t rx = {0};
    int count = 0;
    uint8_t ids[2] = {0, 0};

    for (size_t i = 0; i < n1 + n2; i++) {
        if (emount_parse_byte(&p, wire[i], &rx) == EMOUNT_PARSE_OK) {
            ids[count++] = rx.msg_id;
        }
    }
    CHECK(count == 2 && ids[0] == 0x05 && ids[1] == 0x06, "back-to-back frames decoded cleanly");
}

static void test_aperture_conversions(void) {
    /* Verified table: n * 256 / 3 */
    CHECK(emount_aperture_third_stops_to_raw(0) == 0, "F1.0 -> raw 0");
    CHECK(emount_aperture_third_stops_to_raw(3) == 256, "F1.4 (3 thirds) -> raw 256");
    CHECK(emount_aperture_third_stops_to_raw(6) == 512, "F2.0 (6 thirds) -> raw 512");
    CHECK(emount_aperture_third_stops_to_raw(9) == 768, "F2.8 (9 thirds) -> raw 768");
    CHECK(emount_aperture_third_stops_to_raw(12) == 1024, "F4.0 (12 thirds) -> raw 1024");
    CHECK(emount_aperture_third_stops_to_raw(18) == 1536, "F8.0 (18 thirds) -> raw 1536");

    double f_list[] = {1.4, 2.0, 2.8, 4.0, 5.6, 8.0, 11.0, 16.0};
    for (size_t i = 0; i < sizeof(f_list) / sizeof(f_list[0]); i++) {
        uint16_t raw = emount_fnumber_to_raw(f_list[i]);
        double back = emount_raw_to_fnumber(raw);
        double rel_err = fabs(back - f_list[i]) / f_list[i];
        CHECK(rel_err < 0.04, "F-number roundtrip within 4% (nominal 1/3-stop rounding)");
        int thirds = emount_aperture_raw_to_third_stops(raw);
        CHECK(emount_aperture_third_stops_to_raw(thirds) == raw, "third-stop roundtrip exact");
    }
}

static float sim_focus_fv(int32_t pos, int32_t true_peak) {
    double d = (double)(pos - true_peak);
    /* Realistic CDAF bell curve (sigma = 55 motor units) + small floor */
    return (float)(50.0 + 950.0 * exp(-(d * d) / (2.0 * 55.0 * 55.0)));
}

static void run_cdaf_case(int32_t start_pos, int32_t true_peak, const char *label) {
    emount_cdaf_cfg_t cfg;
    emount_cdaf_default_cfg(&cfg);
    cfg.coarse_step = 24;
    cfg.fine_step = 4;
    cfg.settle_frames = 1;

    emount_cdaf_t af;
    emount_cdaf_start(&af, &cfg, start_pos);

    int32_t pos = start_pos;
    emount_af_state_t st = af.state;
    for (int iter = 0; iter < 200; iter++) {
        int32_t delta = 0;
        float fv = sim_focus_fv(pos, true_peak);
        st = emount_cdaf_update(&af, fv, pos, &delta);
        pos += delta;
        if (st == EMOUNT_AF_LOCKED || st == EMOUNT_AF_FAILED) {
            break;
        }
    }

    int32_t err = abs(pos - true_peak);
    if (st != EMOUNT_AF_LOCKED || err > cfg.fine_step) {
        fprintf(stderr, "CDAF %s: st=%d pos=%d true=%d err=%d\n",
                label, (int)st, pos, true_peak, err);
    }
    CHECK(st == EMOUNT_AF_LOCKED, label);
    CHECK(err <= cfg.fine_step, "CDAF converged within <= 1 fine step of optical peak");
}

static void test_cdaf_hill_climb(void) {
    run_cdaf_case(100, 420, "CDAF from left of peak");
    run_cdaf_case(780, 420, "CDAF from right of peak (auto-reverse)");
    run_cdaf_case(415, 420, "CDAF starting near peak");
    run_cdaf_case(50, 900, "CDAF long travel near close limit");
    run_cdaf_case(300, 10, "CDAF peak near infinity end-stop");
    run_cdaf_case(700, 992, "CDAF peak near close end-stop");
}

int main(void) {
    test_frame_roundtrip();
    test_checksum_modes_and_errors();
    test_empty_payload_and_back_to_back();
    test_aperture_conversions();
    test_cdaf_hill_climb();

    printf("emount_proto tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
