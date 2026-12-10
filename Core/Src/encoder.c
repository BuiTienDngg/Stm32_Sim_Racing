#include "main.h"
#include "encoder.h"
#include <string.h>

extern I2C_HandleTypeDef hi2c1;

enum {
    AS5600_ADDRESS = 0x36 << 1,
    AS5600_STATUS = 0x0b,
    COUNTS_PER_TURN = 4096,
    READ_INTERVAL_MS = 4,
    STALE_MS = 20,
    MAX_STEP = 512 // Reject a jump larger than 45 degrees in one sample.
};

static uint16_t previous_angle, raw_angle;
static int32_t position;
static uint32_t last_attempt, last_good;
static uint8_t magnet_status, io_status;
static bool initialized, scaled, lost_position;

void encoder_init(void) {
    last_attempt = HAL_GetTick() - READ_INTERVAL_MS;
}

bool encoder_begin_calibration(void) {
    if (!initialized || lost_position || (magnet_status & 0x38) != 0x20 ||
        HAL_GetTick() - last_good > STALE_MS) return false;
    scaled = false;
    return true;
}

void encoder_set_scale(const EncoderCalibration *value) {
    (void)value; // Saved travel remains in wheel.c; position is AS5600-only.
    scaled = true;
}

int32_t encoder_position(void) { return position; }
int32_t encoder_absolute_position(void) { return position; }
int32_t encoder_hall_count(void) { return 0; } // Legacy diagnostic field.

bool encoder_healthy(uint32_t now) {
    return initialized && !lost_position && (magnet_status & 0x38) == 0x20 &&
           now - last_good <= STALE_MS;
}

uint8_t encoder_fault(uint32_t now) {
    return encoder_healthy(now) ? 0 : 4;
}

void encoder_task(uint32_t now) {
    if (initialized && now - last_good > STALE_MS) lost_position = true;
    if (now - last_attempt < READ_INTERVAL_MS) return;
    last_attempt = now;
    if (__HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY)) {
        io_status = 2;
        return;
    }
    uint8_t data[3];
    HAL_StatusTypeDef status = HAL_I2C_Mem_Read(&hi2c1, AS5600_ADDRESS, AS5600_STATUS,
                                               I2C_MEMADD_SIZE_8BIT, data, sizeof data, 2);
    if (status != HAL_OK) {
        io_status = 5;
        if (hi2c1.ErrorCode & HAL_I2C_ERROR_AF) io_status = 3;
        if (status == HAL_TIMEOUT || (hi2c1.ErrorCode & HAL_I2C_ERROR_TIMEOUT)) io_status = 4;
        return;
    }
    io_status = 1;
    magnet_status = data[0];
    if ((magnet_status & 0x38) != 0x20) return;
    raw_angle = ((data[1] & 0x0f) << 8) | data[2];
    if (!initialized) {
        previous_angle = raw_angle;
        position = 0; // Wheel is centered before USB power-up.
        initialized = true;
    } else {
        int32_t delta = (int32_t)raw_angle - previous_angle;
        if (delta >= COUNTS_PER_TURN / 2) delta -= COUNTS_PER_TURN;
        if (delta < -COUNTS_PER_TURN / 2) delta += COUNTS_PER_TURN;
        if (delta > MAX_STEP || delta < -MAX_STEP) lost_position = true;
        if (!lost_position) position += delta;
        previous_angle = raw_angle;
    }
    last_good = now;
}

void encoder_status(uint8_t *out) {
    int32_t values[4] = {0, position, position, 0};
    memcpy(out, values, sizeof values);
    memcpy(out + 16, &raw_angle, 2);
    out[18] = (initialized ? 1 : 0) | (encoder_healthy(HAL_GetTick()) ? 2 : 0) |
              (scaled ? 4 : 0) | (lost_position ? 8 : 0) | (io_status << 4);
    out[19] = magnet_status;
}
