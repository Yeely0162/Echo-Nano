/**
 *
 * @license MIT License
 *
 * Copyright (c) 2022 lewis he
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * @file      BQ25895Constants.h
 * @author    Lewis He (lewishe@outlook.com)
 * @date      2023-07-20
 *
 */
#pragma once

// https://www.ti.com/product/BQ25895
#define BQ25895_SLAVE_ADDRESS                                   (0x6B)

#define BQ25895_DEV_REV                                         (0x02)

#define POWERS_BQ25895_VBUS_MASK_VAL(val)                        (val & 0x7F)
#define POWERS_BQ25895_VBAT_MASK_VAL(val)                        (val & 0x7F)
#define POWERS_BQ25895_VSYS_MASK_VAL(val)                        (val & 0x7F)
#define POWERS_BQ25895_NTC_MASK_VAL(val)                         (val & 0x7F)

#define POWERS_BQ25895_VBUS_BASE_VAL                             (2600)
#define POWERS_BQ25895_VBAT_BASE_VAL                             (2304)
#define POWERS_BQ25895_VSYS_BASE_VAL                             (2304)
#define POWERS_BQ25895_NTC_BASE_VAL                              (21)

#define POWERS_BQ25895_VBUS_VOL_STEP                             (100)
#define POWERS_BQ25895_VBAT_VOL_STEP                             (20)
#define POWERS_BQ25895_VSYS_VOL_STEP                             (20)
#define POWERS_BQ25895_NTC_VOL_STEP                              (0.465)

#define POWERS_BQ25895_CHG_STEP_VAL                              (50)
#define POWERS_BQ25895_FAST_CHG_CUR_STEP                         (64)
#define POWERS_BQ25895_FAST_CHG_CURRENT_MIN                     (0)
#define POWERS_BQ25895_FAST_CHG_CURRENT_MAX                     (3008)

#define POWERS_BQ25895_PRE_CHG_CUR_BASE                          (64)
#define POWERS_BQ25895_PRE_CHG_CUR_STEP                          (64)
#define POWERS_BQ25895_PRE_CHG_CURRENT_MIN                      (64)
#define POWERS_BQ25895_PRE_CHG_CURRENT_MAX                      (1024)

#define POWERS_BQ25895_TERM_CHG_CUR_BASE                          (64)
#define POWERS_BQ25895_TERM_CHG_CUR_STEP                          (64)
#define POWERS_BQ25895_TERM_CHG_CURRENT_MIN                      (64)
#define POWERS_BQ25895_TERM_CHG_CURRENT_MAX                      (1024)

#define POWERS_BQ25895_CHG_VOL_BASE                              (3840)
#define POWERS_BQ25895_CHG_VOL_STEP                              (16)
#define POWERS_BQ25895_FAST_CHG_VOL_MIN                          (3840)
#define POWERS_BQ25895_FAST_CHG_VOL_MAX                          (4608)

#define POWERS_BQ25895_SYS_VOL_STEPS                             (100)
#define POWERS_BQ25895_SYS_VOFF_VOL_MIN                          (3000)
#define POWERS_BQ25895_SYS_VOFF_VOL_MAX                          (3700)

#define POWERS_BQ25895_IN_CURRENT_STEP                           (50)
#define POWERS_BQ25895_IN_CURRENT_MIN                            (100)
#define POWERS_BQ25895_IN_CURRENT_MAX                            (3250)

#define POWERS_BQ25895_IN_CURRENT_OPT_STEP                       (50)
#define POWERS_BQ25895_IN_CURRENT_OPT_MIN                        (100)
#define POWERS_BQ25895_IN_CURRENT_OPT_MAX                        (3250)

#define POWERS_BQ25895_IN_CURRENT_OFFSET_STEP                    (100)
#define POWERS_BQ25895_IN_CURRENT_OFFSET_MAX                     (3100)


#define POWERS_BQ25895_BOOTS_VOL_BASE                            (4550)
#define POWERS_BQ25895_BOOTS_VOL_STEP                            (64)
#define POWERS_BQ25895_BOOST_VOL_MIN                             (4550)
#define POWERS_BQ25895_BOOST_VOL_MAX                             (5510)

#define POWERS_BQ25895_IRQ_WTD_FAULT(x)                          (bool)(( x & 0xFF ) >> 7)
#define POWERS_BQ25895_IRQ_BOOST_FAULT(x)                        (bool)(( x & 0xFF ) >> 6)
#define POWERS_BQ25895_IRQ_CHG_FAULT(x)                          (( x >> 4 ) & 0x03)
#define POWERS_BQ25895_IRQ_BAT_FAULT(x)                          (bool)(( x & 0xFF ) >> 3)
#define POWERS_BQ25895_IRQ_NTC_FAULT(x)                          (bool)(( x & 0xFF ) & 0x03)

#define POWERS_BQ25895_VINDPM_VOL_BASE                           (4550)
#define POWERS_BQ25895_VINDPM_VOL_STEPS                          (100)
#define POWERS_BQ25895_VINDPM_VOL_MIN                            (3900)
#define POWERS_BQ25895_VINDPM_VOL_MAX                            (15300)



#define POWERS_BQ25895_BAT_COMP_STEPS                          (20)
#define POWERS_BQ25895_BAT_COMP_MAX                            (140)


#define POWERS_BQ25895_VCLAMP_STEPS                             (32)
#define POWERS_BQ25895_VCLAMP_MAX                               (224)

