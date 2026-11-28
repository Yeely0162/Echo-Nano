/*
 * Quaternion and six-axis Madgwick helpers for the Echo Nano IMU driver.
 *
 * The Madgwick update below is a direct implementation of the 2010 AHRS
 * report (S. Madgwick, "An efficient orientation filter for inertial and
 * inertial/magnetic sensor arrays"). Only the accelerometer correction is
 * used because the MPU6500 has no magnetometer. Yaw is therefore observable
 * only through gyro integration and drifts.
 *
 * This is original C code; no third-party source was copied.
 */
#include "echo_imu.h"

#include <math.h>

static double clampd(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int echo_imu_quaternion_finite(const double q[4])
{
    if (!q) return 0;
    return isfinite(q[0]) && isfinite(q[1]) && isfinite(q[2]) &&
           isfinite(q[3]);
}

void echo_imu_quaternion_normalize(double q[4])
{
    if (!q) return;
    double n = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!isfinite(n) || n < 1e-12) {
        q[0] = 1.0;
        q[1] = q[2] = q[3] = 0.0;
        return;
    }
    q[0] /= n;
    q[1] /= n;
    q[2] /= n;
    q[3] /= n;
}

void echo_imu_euler_to_quaternion(double roll, double pitch, double yaw,
                                  double q[4])
{
    if (!q) return;
    double cr = cos(roll * 0.5);
    double sr = sin(roll * 0.5);
    double cp = cos(pitch * 0.5);
    double sp = sin(pitch * 0.5);
    double cy = cos(yaw * 0.5);
    double sy = sin(yaw * 0.5);

    /* Aerospace ZYX (yaw-pitch-roll), body-to-world. */
    q[0] = cr * cp * cy + sr * sp * sy;
    q[1] = sr * cp * cy - cr * sp * sy;
    q[2] = cr * sp * cy + sr * cp * sy;
    q[3] = cr * cp * sy - sr * sp * cy;
    echo_imu_quaternion_normalize(q);
}

void echo_imu_quaternion_to_euler(const double q[4], double *roll,
                                  double *pitch, double *yaw)
{
    if (!q) return;
    if (roll)
        *roll = atan2(2.0 * (q[0] * q[1] + q[2] * q[3]),
                      1.0 - 2.0 * (q[1] * q[1] + q[2] * q[2]));
    if (pitch)
        *pitch = asin(clampd(2.0 * (q[0] * q[2] - q[3] * q[1]), -1.0, 1.0));
    if (yaw)
        *yaw = atan2(2.0 * (q[0] * q[3] + q[1] * q[2]),
                     1.0 - 2.0 * (q[2] * q[2] + q[3] * q[3]));
}

void echo_imu_madgwick_update(double q[4], const double gyro_rps[3],
                              const double accel_mps2[3], double dt,
                              double beta)
{
    if (!q || !gyro_rps || !accel_mps2 || !isfinite(dt) || dt <= 0.0)
        return;
    if (!echo_imu_quaternion_finite(q))
        echo_imu_quaternion_normalize(q);

    double gx = gyro_rps[0], gy = gyro_rps[1], gz = gyro_rps[2];
    if (!isfinite(gx)) gx = 0.0;
    if (!isfinite(gy)) gy = 0.0;
    if (!isfinite(gz)) gz = 0.0;
    if (!isfinite(beta) || beta < 0.0) beta = 0.0;

    double q0 = q[0], q1 = q[1], q2 = q[2], q3 = q[3];
    double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0;

    double ax = accel_mps2[0], ay = accel_mps2[1], az = accel_mps2[2];
    double anorm = sqrt(ax * ax + ay * ay + az * az);
    if (isfinite(anorm) && anorm > 1e-6) {
        ax /= anorm;
        ay /= anorm;
        az /= anorm;

        /* Estimated gravity direction in the body frame. */
        double vx = 2.0 * (q1 * q3 - q0 * q2);
        double vy = 2.0 * (q0 * q1 + q2 * q3);
        double vz = q0 * q0 - q1 * q1 - q2 * q2 + q3 * q3;

        /* Objective f = estimated - measured; J is its Jacobian. The
         * correction below is -beta * J^T f, i.e. gradient descent. */
        double f0 = vx - ax;
        double f1 = vy - ay;
        double f2 = vz - az;

        /* J^T * f. */
        s0 = -2.0 * q2 * f0 + 2.0 * q1 * f1;
        s1 = 2.0 * q3 * f0 + 2.0 * q0 * f1 - 4.0 * q1 * f2;
        s2 = -2.0 * q0 * f0 + 2.0 * q3 * f1 - 4.0 * q2 * f2;
        s3 = 2.0 * q1 * f0 + 2.0 * q2 * f1;

        double sn = sqrt(s0 * s0 + s1 * s1 + s2 * s2 + s3 * s3);
        if (isfinite(sn) && sn > 1e-12) {
            s0 /= sn;
            s1 /= sn;
            s2 /= sn;
            s3 /= sn;
        } else {
            s0 = s1 = s2 = s3 = 0.0;
        }
    }

    /* Madgwick integrates qDot = 0.5*q (x) omega - beta * grad(f).
     * Both terms must be scaled by dt; applying -beta*grad(f) as a direct
     * increment makes the correction gain depend on the sample interval. */
    double d0 = (0.5 * (-q1 * gx - q2 * gy - q3 * gz) - beta * s0) * dt;
    double d1 = (0.5 * ( q0 * gx + q2 * gz - q3 * gy) - beta * s1) * dt;
    double d2 = (0.5 * ( q0 * gy - q1 * gz + q3 * gx) - beta * s2) * dt;
    double d3 = (0.5 * ( q0 * gz + q1 * gy - q2 * gx) - beta * s3) * dt;

    q[0] = q0 + d0;
    q[1] = q1 + d1;
    q[2] = q2 + d2;
    q[3] = q3 + d3;
    echo_imu_quaternion_normalize(q);
}
