#ifndef STEERPIDTUNING_H
#define STEERPIDTUNING_H

#include <QtGlobal>

#define STEER_PID_TUNING_GEOMETRY_PARAM_LIST(X) \
    X(T_goal, 0.10, 0.04, 0.30) \
    X(rho_path, 1.18, 0.50, 2.50) \
    X(ell_stop_ratio, 0.16, 0.02, 1.00) \
    X(ell_stop_min, 0.012, 0.0, 0.25) \
    X(k_phi, 1.8, 0.0, 8.0) \
    X(s0, 0.22, 0.01, 3.00) \
    X(goal_reset_eps, 0.020, 0.001, 0.300) \
    X(ell0_min, 0.05, 0.005, 1.00) \
    X(Kp_phi, 900.0, 0.0, 4000.0) \
    X(Kd_phi, 48.0, 0.0, 400.0) \
    X(Ki_phi, 0.0, 0.0, 200.0) \
    X(leak_Iphi, 6.0, 0.0, 30.0) \
    X(Iphi_max, 0.20, 0.01, 2.00) \
    X(beta_max, 0.50, 0.0, 1.50) \
    X(nu_curve, 1.00, 1.00, 2.00) \
    X(g0_arc, 0.22, 0.0, 0.95) \
    X(T_beta, 0.012, 0.001, 0.200) \
    X(T_sigma, 0.020, 0.001, 0.200) \
    X(Kp_t, 220.0, 0.0, 1500.0) \
    X(Kd_t, 34.0, 0.0, 300.0) \
    X(Ki_t, 0.0, 0.0, 200.0) \
    X(Kp_n, 140.0, 0.0, 1500.0) \
    X(Kd_n, 22.0, 0.0, 300.0) \
    X(Ki_n, 0.0, 0.0, 200.0) \
    X(leak_It, 6.0, 0.0, 30.0) \
    X(leak_In, 6.0, 0.0, 30.0) \
    X(It_max, 0.20, 0.01, 2.00) \
    X(In_max, 0.20, 0.01, 2.00) \
    X(goal_snap_dist, 0.015, 0.0, 0.10) \
    X(goal_snap_speed, 0.10, 0.01, 1.00) \
    X(v_clip, 12.0, 1.0, 40.0)

#define STEER_PID_TUNING_PRESSURE_PARAM_LIST(X) \
    X(T_Lf, 0.030, 0.001, 0.300) \
    X(T_Ls, 0.220, 0.010, 1.000) \
    X(l_v, 1.00, 0.0, 5.0) \
    X(l_a, 0.08, 0.0, 1.0) \
    X(n_b, 0.20, 0.0, 1.5) \
    X(n_min, 0.08, 0.0, 1.5) \
    X(n_max, 1.20, 0.1, 3.0) \
    X(c_r, 0.55, 0.0, 2.5) \
    X(c_f, 0.35, 0.0, 2.0) \
    X(c_s, 0.18, 0.0, 2.0) \
    X(T_n, 0.020, 0.005, 0.150) \
    X(A0, 0.035, 0.001, 0.300) \
    X(A_min, 0.010, 0.001, 0.200) \
    X(A_max, 0.120, 0.010, 0.400) \
    X(a_n, 0.10, 0.0, 1.0) \
    X(a_s, 0.020, 0.0, 1.0) \
    X(T_A, 0.045, 0.005, 0.300)

#define STEER_PID_TUNING_DEFORMATION_PARAM_LIST(X) \
    X(T_xi, 0.045, 0.005, 0.300) \
    X(rho_min, 0.15, 0.0, 1.0) \
    X(c_xi, 1.20, 0.0, 5.0) \
    X(xi0, 0.06, 0.01, 0.50) \
    X(xi_n, 0.10, 0.0, 0.60) \
    X(xi_A, 0.10, 0.0, 0.60) \
    X(T_rho, 0.060, 0.005, 0.300) \
    X(chi0, 0.04, 0.0, 0.40) \
    X(c_chi, 0.40, 0.0, 2.0) \
    X(c_arc, 0.20, 0.0, 1.5) \
    X(chi_max, 0.60, 0.0, 1.5) \
    X(T_chi, 0.040, 0.005, 0.200) \
    X(eta0, 0.16, 0.0, 1.0) \
    X(eta_w, 0.10, 0.01, 1.0) \
    X(xi_dir, 0.01, 0.0, 0.20) \
    X(delta0, 0.0, -3.141592653589793, 3.141592653589793) \
    X(T_psi, 0.055, 0.005, 0.200)

#define STEER_PID_TUNING_READOUT_PARAM_LIST(X) \
    X(p0, 0.10, -6.0, 6.0) \
    X(p_n, 0.65, 0.0, 8.0) \
    X(p_f, 0.18, 0.0, 3.0) \
    X(p_a, 0.10, 0.0, 3.0) \
    X(area_scale_ratio, 0.80, 0.20, 2.0)

#define STEER_PID_TUNING_PARAM_LIST(X) \
    STEER_PID_TUNING_GEOMETRY_PARAM_LIST(X) \
    STEER_PID_TUNING_PRESSURE_PARAM_LIST(X) \
    STEER_PID_TUNING_DEFORMATION_PARAM_LIST(X) \
    STEER_PID_TUNING_READOUT_PARAM_LIST(X)

struct SteerTuningEntry
{
    qreal percent = 100.0;
    qreal absoluteValue = 0.0;
    bool useAbsoluteValue = false;

    constexpr SteerTuningEntry() = default;
    constexpr explicit SteerTuningEntry(qreal defaultValue)
        : percent(100.0), absoluteValue(defaultValue), useAbsoluteValue(false)
    {
    }
};

struct SteerPidTuningProfile
{
#define DECLARE_STEER_TUNING_FIELD(name, defaultValue, minValue, maxValue) \
    SteerTuningEntry name { defaultValue };
    STEER_PID_TUNING_PARAM_LIST(DECLARE_STEER_TUNING_FIELD)
#undef DECLARE_STEER_TUNING_FIELD
};

inline SteerTuningEntry sanitizeSteerTuningEntry(const SteerTuningEntry &entry,
                                                 qreal defaultValue,
                                                 qreal minValue,
                                                 qreal maxValue)
{
    SteerTuningEntry sanitized = entry;
    if (!qIsFinite(sanitized.percent)) {
        sanitized.percent = 100.0;
    }
    sanitized.percent = qBound<qreal>(10.0, sanitized.percent, 500.0);

    if (!qIsFinite(sanitized.absoluteValue)) {
        sanitized.absoluteValue = defaultValue;
    }
    sanitized.absoluteValue = qBound<qreal>(minValue, sanitized.absoluteValue, maxValue);
    return sanitized;
}

inline SteerPidTuningProfile sanitizeSteerPidTuningProfile(const SteerPidTuningProfile &profile)
{
    SteerPidTuningProfile sanitized = profile;
#define SANITIZE_STEER_TUNING_FIELD(name, defaultValue, minValue, maxValue) \
    sanitized.name = sanitizeSteerTuningEntry(profile.name, defaultValue, minValue, maxValue);
    STEER_PID_TUNING_PARAM_LIST(SANITIZE_STEER_TUNING_FIELD)
#undef SANITIZE_STEER_TUNING_FIELD
    return sanitized;
}

#endif // STEERPIDTUNING_H
