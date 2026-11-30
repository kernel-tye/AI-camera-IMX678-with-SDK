#include "emount_proto.h"

#include <math.h>
#include <string.h>

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

uint16_t emount_checksum(const uint8_t *frame, size_t frame_len,
                         emount_ck_mode_t mode, emount_ck_fn_t custom_ck) {
    if (!frame || frame_len < EMOUNT_MIN_FRAME_LEN) {
        return 0;
    }
    if (custom_ck) {
        return custom_ck(frame, frame_len);
    }

    size_t start = 1U;
    switch (mode) {
        case EMOUNT_CK_SUM_FROM_SOF:
            start = 0U;
            break;
        case EMOUNT_CK_SUM_FROM_CLASS:
            start = 3U;
            break;
        case EMOUNT_CK_SUM_FROM_LEN:
        default:
            start = 1U;
            break;
    }

    /* Sum bytes up to (but excluding) ck_lo, ck_hi, 0x55 */
    size_t end = frame_len - EMOUNT_TRL_LEN;
    uint32_t sum = 0;
    for (size_t i = start; i < end; i++) {
        sum += frame[i];
    }
    return (uint16_t)(sum & 0xFFFFU);
}

size_t emount_encode(const emount_frame_t *frame,
                     uint8_t *out_buf, size_t out_cap,
                     emount_ck_mode_t mode, emount_ck_fn_t custom_ck) {
    if (!frame || !out_buf) {
        return 0;
    }
    if (frame->payload_len > EMOUNT_MAX_PAYLOAD_LEN) {
        return 0;
    }

    size_t total_len = EMOUNT_MIN_FRAME_LEN + (size_t)frame->payload_len;
    if (out_cap < total_len) {
        return 0;
    }

    out_buf[0] = (uint8_t)EMOUNT_SOF;
    write_le16(&out_buf[1], (uint16_t)total_len);
    out_buf[3] = frame->msg_class;
    out_buf[4] = frame->seq;
    out_buf[5] = frame->msg_id;
    if (frame->payload_len > 0U) {
        memcpy(&out_buf[6], frame->payload, frame->payload_len);
    }

    uint16_t ck = emount_checksum(out_buf, total_len, mode, custom_ck);
    write_le16(&out_buf[total_len - 3U], ck);
    out_buf[total_len - 1U] = (uint8_t)EMOUNT_EOF;
    return total_len;
}

void emount_parser_init(emount_parser_t *p, emount_ck_mode_t mode,
                        emount_ck_fn_t custom_ck) {
    if (!p) {
        return;
    }
    memset(p, 0, sizeof(*p));
    p->ck_mode = mode;
    p->custom_ck = custom_ck;
}

void emount_parser_reset(emount_parser_t *p) {
    if (!p) {
        return;
    }
    p->pos = 0;
    p->expected_len = 0;
}

emount_parse_status_t emount_parse_byte(emount_parser_t *p, uint8_t byte,
                                        emount_frame_t *out_frame) {
    if (!p || !out_frame) {
        return EMOUNT_PARSE_ERR_LEN;
    }

    /* Idle: scan for SOF (0xF0), silently skipping trailing 0x00 padding / noise */
    if (p->pos == 0U) {
        if (byte != (uint8_t)EMOUNT_SOF) {
            return EMOUNT_PARSE_IDLE;
        }
        p->buf[0] = byte;
        p->pos = 1U;
        p->expected_len = 0U;
        return EMOUNT_PARSE_NEED_MORE;
    }

    p->buf[p->pos++] = byte;

    /* Once len_lo and len_hi arrive (3 bytes received), validate frame length */
    if (p->pos == 3U) {
        uint16_t len = read_le16(&p->buf[1]);
        if (len < EMOUNT_MIN_FRAME_LEN || len > EMOUNT_MAX_FRAME_LEN) {
            p->rx_err_len++;
            emount_parser_reset(p);
            /* If the byte that broke length was itself 0xF0, resync immediately */
            if (byte == (uint8_t)EMOUNT_SOF) {
                p->buf[0] = byte;
                p->pos = 1U;
            }
            return EMOUNT_PARSE_ERR_LEN;
        }
        p->expected_len = len;
        return EMOUNT_PARSE_NEED_MORE;
    }

    if (p->expected_len == 0U || p->pos < p->expected_len) {
        return EMOUNT_PARSE_NEED_MORE;
    }

    /* Full frame collected */
    size_t frame_len = p->expected_len;
    uint8_t eof = p->buf[frame_len - 1U];
    if (eof != (uint8_t)EMOUNT_EOF) {
        p->rx_err_eof++;
        emount_parser_reset(p);
        return EMOUNT_PARSE_ERR_EOF;
    }

    uint16_t rx_ck = read_le16(&p->buf[frame_len - 3U]);
    uint16_t calc_ck = emount_checksum(p->buf, frame_len, p->ck_mode, p->custom_ck);
    if (rx_ck != calc_ck) {
        p->rx_err_ck++;
        emount_parser_reset(p);
        return EMOUNT_PARSE_ERR_CHECKSUM;
    }

    out_frame->msg_class = p->buf[3];
    out_frame->seq = p->buf[4];
    out_frame->msg_id = p->buf[5];
    out_frame->payload_len = (uint16_t)(frame_len - EMOUNT_MIN_FRAME_LEN);
    if (out_frame->payload_len > 0U) {
        memcpy(out_frame->payload, &p->buf[6], out_frame->payload_len);
    }

    p->rx_ok++;
    emount_parser_reset(p);
    return EMOUNT_PARSE_OK;
}

/* =========================================================================
 * Aperture helpers: abstract value = round(n * 256 / 3)
 * ========================================================================= */

uint16_t emount_aperture_third_stops_to_raw(int third_stops) {
    if (third_stops <= 0) {
        return 0U;
    }
    /* Round to nearest integer: (n * 256 + 1) / 3 */
    long v = ((long)third_stops * 256L + 1L) / 3L;
    if (v > 65535L) {
        v = 65535L;
    }
    return (uint16_t)v;
}

int emount_aperture_raw_to_third_stops(uint16_t raw) {
    /* Inverse of n * 256 / 3 -> round(raw * 3 / 256) */
    return (int)(((uint32_t)raw * 3U + 128U) / 256U);
}

uint16_t emount_fnumber_to_raw(double fnumber) {
    if (fnumber <= 1.0) {
        return 0U;
    }
    /* F = 2^(n / 6) => n = 6 * log2(F) */
    double n = 6.0 * (log(fnumber) / log(2.0));
    int third_stops = (int)llround(n);
    return emount_aperture_third_stops_to_raw(third_stops);
}

double emount_raw_to_fnumber(uint16_t raw) {
    /* F = 2^((raw * 3 / 256) / 6) = 2^(raw / 512) */
    return pow(2.0, (double)raw / 512.0);
}

/* =========================================================================
 * CDAF hill-climbing controller
 * ========================================================================= */

static int32_t clamp_delta(const emount_cdaf_cfg_t *cfg, int32_t cur_pos, int32_t delta) {
    int32_t target = cur_pos + delta;
    if (target < cfg->min_pos) {
        target = cfg->min_pos;
    }
    if (target > cfg->max_pos) {
        target = cfg->max_pos;
    }
    return target - cur_pos;
}

void emount_cdaf_default_cfg(emount_cdaf_cfg_t *cfg) {
    if (!cfg) {
        return;
    }
    cfg->coarse_step   = 24;
    cfg->fine_step     = 4;
    cfg->min_pos       = 0;
    cfg->max_pos       = 1000;
    cfg->settle_frames = 1;
    cfg->drop_confirm  = 2;
    cfg->max_steps     = 120;
    cfg->drop_ratio    = 0.97f;
}

void emount_cdaf_start(emount_cdaf_t *af, const emount_cdaf_cfg_t *cfg,
                       int32_t initial_pos) {
    if (!af) {
        return;
    }
    memset(af, 0, sizeof(*af));
    if (cfg) {
        af->cfg = *cfg;
    } else {
        emount_cdaf_default_cfg(&af->cfg);
    }
    af->state   = EMOUNT_AF_COARSE_SCAN;
    af->cur_pos = initial_pos;
    af->best_pos = initial_pos;
    af->best_fv = -1.0f;
    af->fine_best_fv = -1.0f;
    af->start_fv = -1.0f;
    af->dir     = 1;
}

void emount_cdaf_stop(emount_cdaf_t *af) {
    if (!af) {
        return;
    }
    af->state = EMOUNT_AF_IDLE;
}

emount_af_state_t emount_cdaf_update(emount_cdaf_t *af, float fv,
                                     int32_t cur_pos, int32_t *out_delta) {
    if (!af || !out_delta) {
        return EMOUNT_AF_FAILED;
    }
    *out_delta = 0;

    if (af->state == EMOUNT_AF_IDLE ||
        af->state == EMOUNT_AF_LOCKED ||
        af->state == EMOUNT_AF_FAILED) {
        return af->state;
    }

    af->cur_pos = cur_pos;

    /* Wait for lens focus group + sensor exposure latency to settle */
    if (af->wait_cnt > 0U) {
        af->wait_cnt--;
        return af->state;
    }

    if (af->step_cnt >= af->cfg.max_steps) {
        /* Go back to best observed position if we have a valid peak */
        if (af->best_fv > 0.0f) {
            *out_delta = clamp_delta(&af->cfg, cur_pos, af->best_pos - cur_pos);
            af->state = EMOUNT_AF_LOCKED;
        } else {
            af->state = EMOUNT_AF_FAILED;
        }
        return af->state;
    }

    /* First sample initializes baseline and takes first coarse step */
    if (af->best_fv < 0.0f) {
        af->best_fv  = fv;
        af->start_fv = fv;
        af->best_pos = cur_pos;
        int32_t step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.coarse_step);
        if (step == 0) {
            af->dir = -af->dir;
            step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.coarse_step);
        }
        *out_delta = step;
        af->wait_cnt = af->cfg.settle_frames;
        af->step_cnt++;
        return af->state;
    }

    if (fv > af->best_fv) {
        af->best_fv  = fv;
        af->best_pos = cur_pos;
    }

    if (af->state == EMOUNT_AF_COARSE_SCAN) {
        if (fv >= af->best_fv) {
            af->drop_cnt = 0U;
        } else if (fv < af->best_fv * af->cfg.drop_ratio) {
            af->drop_cnt++;
        }
        /*
         * If the very first move(s) immediately dropped below starting fv and we
         * haven't reversed yet, we likely started going downhill -> flip direction.
         */
        if (af->drop_cnt >= 1U && af->best_pos == af->cur_pos - af->dir * af->cfg.coarse_step &&
            !af->reversed_once && af->best_fv <= af->start_fv * 1.01f) {
            af->reversed_once = 1U;
            af->dir = -af->dir;
            af->drop_cnt = 0U;
            int32_t step = clamp_delta(&af->cfg, cur_pos,
                                       (af->best_pos - cur_pos) + af->dir * af->cfg.coarse_step);
            *out_delta = step;
            af->wait_cnt = af->cfg.settle_frames;
            af->step_cnt++;
            return af->state;
        }

        if (af->drop_cnt >= af->cfg.drop_confirm) {
            /* Passed peak during coarse scan -> switch to fine scan in reverse */
            af->state = EMOUNT_AF_FINE_SCAN;
            af->dir = -af->dir;
            af->drop_cnt = 0U;
            af->fine_best_fv = -1.0f;
            /* Jump to one coarse step past best_pos on the near side, then sweep finely across best_pos */
            int32_t start_fine = af->best_pos - af->dir * af->cfg.coarse_step;
            int32_t step = clamp_delta(&af->cfg, cur_pos, start_fine - cur_pos);
            if (step == 0) {
                step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.fine_step);
            }
            *out_delta = step;
            af->wait_cnt = af->cfg.settle_frames;
            af->step_cnt++;
            return af->state;
        }

        /* Continue coarse stepping; reverse if hitting soft end-stop */
        int32_t step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.coarse_step);
        if (step == 0) {
            if (!af->reversed_once) {
                af->reversed_once = 1U;
                af->dir = -af->dir;
                af->drop_cnt = 0U;
                step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.coarse_step);
            } else {
                af->state = EMOUNT_AF_FINE_SCAN;
                af->dir = -af->dir;
                af->drop_cnt = 0U;
                af->fine_best_fv = -1.0f;
                int32_t start_fine = af->best_pos - af->dir * af->cfg.coarse_step;
                step = clamp_delta(&af->cfg, cur_pos, start_fine - cur_pos);
                if (step == 0) {
                    step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.fine_step);
                }
            }
        }
        *out_delta = step;
        af->wait_cnt = af->cfg.settle_frames;
        af->step_cnt++;
        return af->state;
    }

    if (af->state == EMOUNT_AF_FINE_SCAN) {
        /* Track local fine-pass peak so climbing from start_fine never trips drop_cnt */
        if (af->fine_best_fv < 0.0f || fv > af->fine_best_fv) {
            af->fine_best_fv = fv;
            af->drop_cnt = 0U;
        } else if (fv < af->fine_best_fv * af->cfg.drop_ratio) {
            af->drop_cnt++;
        }

        if (af->drop_cnt >= af->cfg.drop_confirm) {
            /* Fine peak passed -> move back to exact best_pos and lock */
            *out_delta = clamp_delta(&af->cfg, cur_pos, af->best_pos - cur_pos);
            af->state = EMOUNT_AF_LOCKED;
            return af->state;
        }

        int32_t step = clamp_delta(&af->cfg, cur_pos, af->dir * af->cfg.fine_step);
        if (step == 0) {
            *out_delta = clamp_delta(&af->cfg, cur_pos, af->best_pos - cur_pos);
            af->state = EMOUNT_AF_LOCKED;
            return af->state;
        }
        *out_delta = step;
        af->wait_cnt = af->cfg.settle_frames;
        af->step_cnt++;
        return af->state;
    }

    return af->state;
}
