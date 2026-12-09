#pragma once
#include <cstdint>

int s2n_moveto_native(uint32_t uid, double x, double y, double z, int gait, float succ, int prio, int flags,
                      int wstate);
int s2n_moveto_native_rot(uint32_t uid, double x, double y, double z, int gait, float succ, int prio, int flags,
                          int wstate, double yaw);
int s2n_goal_snap(uint32_t uid, char *out, int n);
