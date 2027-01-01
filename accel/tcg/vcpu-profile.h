/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ACCEL_TCG_VCPU_PROFILE_H
#define ACCEL_TCG_VCPU_PROFILE_H

void vcpu_profile_register_hooks(void);
void vcpu_profile_symbol_anchor(void);
void vcpu_profile_record_exception(int exception_index);

#endif
