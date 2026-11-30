#ifndef EMOUNT_PROTO_H
#define EMOUNT_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Sony E-Mount physical / framing constants
 * Reference: weiziqian/E-mount-protocol-RE, Entropy512/emount_tools
 * ========================================================================= */

#define EMOUNT_BAUD_INIT        750000U   /* Initial handshake baudrate (8N1) */
#define EMOUNT_BAUD_RUN         1500000U  /* Normal ~60Hz loop baudrate (8N1) */

#define EMOUNT_SOF              0xF0U     /* Start-of-frame marker */
#define EMOUNT_EOF              0x55U     /* End-of-frame terminator */

#define EMOUNT_HDR_LEN          6U        /* SOF + len(2) + class + seq + id */
#define EMOUNT_TRL_LEN          3U        /* ck(2) + EOF */
#define EMOUNT_MIN_FRAME_LEN    (EMOUNT_HDR_LEN + EMOUNT_TRL_LEN) /* 9 bytes */
#define EMOUNT_MAX_PAYLOAD_LEN  256U
#define EMOUNT_MAX_FRAME_LEN    (EMOUNT_MIN_FRAME_LEN + EMOUNT_MAX_PAYLOAD_LEN)

/* Message classes */
#define EMOUNT_CLASS_NORMAL     0x01U     /* ~60Hz normal running loop */
#define EMOUNT_CLASS_INIT       0x02U     /* Startup handshake & baud switch */

/* Known Class 0x01 message IDs */
#define EMOUNT_ID_BODY_CTRL     0x03U     /* Body -> Lens: control / aperture */
#define EMOUNT_ID_BODY_FOCUS    0x04U     /* Body -> Lens: focus drive cmds */
#define EMOUNT_ID_LENS_STATUS   0x05U     /* Lens -> Body: optical/aperture info */
#define EMOUNT_ID_LENS_FOCUS    0x06U     /* Lens -> Body: real-time focus pos */
#define EMOUNT_ID_ASYNC_IRIS    0x51U     /* Body -> Lens: async iris command */

/*
 * Checksum coverage selector.
 * TODO(hw-capture): Confirm exact checksum span against a live logic-analyzer
 * capture of your target Sony E-mount lens, then lock the default here.
 */
typedef enum {
    EMOUNT_CK_SUM_FROM_LEN   = 0, /* 16-bit sum of frame[1 .. len-4] (default) */
    EMOUNT_CK_SUM_FROM_SOF   = 1, /* 16-bit sum of frame[0 .. len-4] */
    EMOUNT_CK_SUM_FROM_CLASS = 2, /* 16-bit sum of frame[3 .. len-4] */
} emount_ck_mode_t;

typedef uint16_t (*emount_ck_fn_t)(const uint8_t *frame, size_t frame_len);

/* Parsed or outbound E-Mount frame */
typedef struct {
    uint8_t  msg_class;
    uint8_t  seq;
    uint8_t  msg_id;
    uint16_t payload_len;
    uint8_t  payload[EMOUNT_MAX_PAYLOAD_LEN];
} emount_frame_t;

/* Streaming byte-by-byte parser */
typedef enum {
    EMOUNT_PARSE_IDLE = 0,
    EMOUNT_PARSE_NEED_MORE = 1,
    EMOUNT_PARSE_OK = 2,
    EMOUNT_PARSE_ERR_LEN = -1,
    EMOUNT_PARSE_ERR_EOF = -2,
    EMOUNT_PARSE_ERR_CHECKSUM = -3,
} emount_parse_status_t;

typedef struct {
    uint8_t          buf[EMOUNT_MAX_FRAME_LEN];
    size_t           pos;
    uint16_t         expected_len;
    emount_ck_mode_t ck_mode;
    emount_ck_fn_t   custom_ck; /* optional override if non-NULL */
    uint32_t         rx_ok;
    uint32_t         rx_err_len;
    uint32_t         rx_err_eof;
    uint32_t         rx_err_ck;
} emount_parser_t;

/* =========================================================================
 * Frame checksum, encoding & streaming decoding
 * ========================================================================= */

uint16_t emount_checksum(const uint8_t *frame, size_t frame_len,
                         emount_ck_mode_t mode, emount_ck_fn_t custom_ck);

/*
 * Encode `frame` into `out_buf` (capacity `out_cap`).
 * Returns total encoded length (>= 9) on success, or 0 on error.
 */
size_t emount_encode(const emount_frame_t *frame,
                     uint8_t *out_buf, size_t out_cap,
                     emount_ck_mode_t mode, emount_ck_fn_t custom_ck);

void emount_parser_init(emount_parser_t *p, emount_ck_mode_t mode,
                        emount_ck_fn_t custom_ck);
void emount_parser_reset(emount_parser_t *p);

/*
 * Feed one UART byte into the streaming parser.
 * - Returns EMOUNT_PARSE_OK when a complete, checksum-valid frame is written
 *   into `out_frame`.
 * - Ignores idle/padding bytes (such as trailing 0x00) while waiting for 0xF0.
 * - On framing/checksum error, resets parser state and returns a negative code.
 */
emount_parse_status_t emount_parse_byte(emount_parser_t *p, uint8_t byte,
                                        emount_frame_t *out_frame);

/* =========================================================================
 * Aperture scale helpers (verified: abstract value = round(n * 256 / 3))
 * where n = 0 corresponds to F1.0, n = 3 -> F1.4, n = 6 -> F2.0, etc.
 * (each +1 in n is +1/3 EV stop: F = 2^(n / 6)).
 * ========================================================================= */

uint16_t emount_aperture_third_stops_to_raw(int third_stops);
int      emount_aperture_raw_to_third_stops(uint16_t raw);
uint16_t emount_fnumber_to_raw(double fnumber);
double   emount_raw_to_fnumber(uint16_t raw);

/* =========================================================================
 * CDAF contrast-AF hill-climbing controller (for Hi3519DV500 sample_venc)
 *
 * Driven by live focus-value (`fv`) from YuNet eye/face ROI or center ROI.
 * Outputs signed focus step deltas to the lens bridge (positive = toward near
 * or far depending on lens convention; sign is handled symmetrically).
 * ========================================================================= */

typedef enum {
    EMOUNT_AF_IDLE = 0,
    EMOUNT_AF_COARSE_SCAN,
    EMOUNT_AF_FINE_SCAN,
    EMOUNT_AF_LOCKED,
    EMOUNT_AF_FAILED,
} emount_af_state_t;

typedef struct {
    int32_t  coarse_step;     /* e.g. 24 motor units */
    int32_t  fine_step;       /* e.g. 4 motor units */
    int32_t  min_pos;         /* soft lower limit (e.g. 0 = infinity) */
    int32_t  max_pos;         /* soft upper limit (e.g. 1000 = close focus) */
    uint8_t  settle_frames;   /* frames to wait after issuing a move (1..3) */
    uint8_t  drop_confirm;    /* consecutive fv drops to confirm peak (2..3) */
    uint16_t max_steps;       /* safety cap on total AF iterations */
    float    drop_ratio;      /* e.g. 0.96f: fv < best_fv * drop_ratio counts as drop */
} emount_cdaf_cfg_t;

typedef struct {
    emount_cdaf_cfg_t cfg;
    emount_af_state_t state;
    int32_t           cur_pos;
    int32_t           best_pos;
    float             best_fv;
    float             fine_best_fv;
    float             start_fv;
    int32_t           dir;            /* +1 or -1 */
    uint8_t           wait_cnt;
    uint8_t           drop_cnt;
    uint8_t           reversed_once;
    uint16_t          step_cnt;
} emount_cdaf_t;

void emount_cdaf_default_cfg(emount_cdaf_cfg_t *cfg);
void emount_cdaf_start(emount_cdaf_t *af, const emount_cdaf_cfg_t *cfg,
                       int32_t initial_pos);
void emount_cdaf_stop(emount_cdaf_t *af);

/*
 * Feed current frame's sharpness score `fv` and lens position `cur_pos`.
 * Writes desired signed relative move into `*out_delta` (0 = stay/settling).
 * Returns current AF state.
 */
emount_af_state_t emount_cdaf_update(emount_cdaf_t *af, float fv,
                                     int32_t cur_pos, int32_t *out_delta);

#ifdef __cplusplus
}
#endif

#endif /* EMOUNT_PROTO_H */
