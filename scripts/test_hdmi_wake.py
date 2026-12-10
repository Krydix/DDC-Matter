#!/usr/bin/env python3
"""Host regression checks for the HDMI GPIO sequence and failure cleanup."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HEADERS = {
    'esp_err.h': '''#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 1
#define ESP_ERR_NOT_SUPPORTED 2
''',
    'driver/gpio.h': '''#pragma once
#include <stdint.h>
#include "esp_err.h"
#define GPIO_NUM_26 26
#define GPIO_NUM_27 27
#define GPIO_NUM_34 34
#define GPIO_MODE_OUTPUT_OD 3
#define GPIO_MODE_INPUT 1
#define GPIO_PULLUP_DISABLE 0
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
typedef struct {uint64_t pin_bit_mask; int mode,pull_up_en,pull_down_en,intr_type;} gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *c);
esp_err_t gpio_set_level(int pin, int level);
int gpio_get_level(int pin);
''',
    'freertos/FreeRTOS.h': '#pragma once\n#define pdMS_TO_TICKS(x) (x)\n',
    'freertos/task.h': '#pragma once\nvoid vTaskDelay(unsigned ticks);\n',
}
TEST = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "hdmi_wake.h"
#include "driver/gpio.h"
static int calls, power=1, ddc=1, fail_off;
static unsigned off_delay, elapsed;
static int restore_power, restore_ddc, low_order;
esp_err_t gpio_config(const gpio_config_t *c) {
    ++calls;
    assert(c->pull_up_en==0 && c->pull_down_en==0);
    if(c->mode==GPIO_MODE_OUTPUT_OD) assert(c->pin_bit_mask==((1ULL<<26)|(1ULL<<27)));
    else assert(c->mode==GPIO_MODE_INPUT && c->pin_bit_mask==(1ULL<<34));
    return ESP_OK;
}
esp_err_t gpio_set_level(int pin,int level) {
    ++calls;
    assert(pin==26 || pin==27); /* Never drive monitor HPD. */
    if(pin==27 && level==0) {assert(power==1); low_order=1;}
    if(pin==26 && level==0) {assert(ddc==0 && low_order==1); low_order=2; if(fail_off)return ESP_FAIL;}
    if(pin==26 && level==1) {power=1; ++restore_power;}
    if(pin==27 && level==1) {assert(power==1); ddc=1; ++restore_ddc;}
    if(pin==26)power=level; else ddc=level;
    return ESP_OK;
}
int gpio_get_level(int pin) {++calls;assert(pin==34 && power==1 && ddc==1);return 1;}
void vTaskDelay(unsigned ms) {++calls;elapsed+=ms;if(!power){assert(!ddc);off_delay+=ms;}}
int main(int argc,char **argv) {
    bool hpd=true;
    assert(hdmi_wake_pulse(99,&hpd)==ESP_ERR_INVALID_ARG);
    assert(hdmi_wake_pulse(5001,&hpd)==ESP_ERR_INVALID_ARG);
    assert(hdmi_wake_pulse(2000,NULL)==ESP_ERR_INVALID_ARG);
    assert(calls==0);
    if(strcmp(argv[1],"disabled")==0) {
        assert(!hdmi_wake_supported());
        assert(hdmi_wake_pulse(2000,&hpd)==ESP_ERR_NOT_SUPPORTED);
        assert(!hpd && calls==0);
    } else {
        assert(hdmi_wake_supported());
        fail_off=strcmp(argv[1],"failure")==0;
        int result=hdmi_wake_pulse(2000,&hpd);
        assert(result==(fail_off?ESP_FAIL:ESP_OK));
        assert(power==1 && ddc==1 && hpd);
        assert(restore_power>=2 && restore_ddc>=2);
        assert(off_delay==(fail_off?0:2000));
        assert(elapsed==(fail_off?1120:3120));
        if(!fail_off) {
            off_delay=0;elapsed=0;
            assert(hdmi_wake_pulse(100,&hpd)==ESP_OK);
            assert(off_delay==100 && elapsed==1220);
        }
    }
    puts(argv[1]);return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='ddcmatter-wake-test-') as tmp:
    tmp = Path(tmp)
    for name, content in HEADERS.items():
        f=tmp/name;f.parent.mkdir(parents=True,exist_ok=True);f.write_text(content)
    (tmp/'test.c').write_text(TEST)
    for enabled in [False,True]:
        (tmp/'sdkconfig.h').write_text(f'#define CONFIG_DDCMATTER_HDMI_WAKE {int(enabled)}\n')
        binary=tmp/'test'
        subprocess.run([os.environ.get('CC','cc'),'-std=c11','-Wall','-Wextra','-Werror',
            '-Wno-unused-parameter',f'-I{tmp}',f'-I{ROOT / "main"}',str(ROOT/'main/hdmi_wake.c'),
            str(tmp/'test.c'),'-o',str(binary)],check=True)
        for scenario in (['normal','failure'] if enabled else ['disabled']):
            subprocess.run([str(binary),scenario],check=True)
print('HDMI wake: disabled-board behavior, timing, isolation and error restoration passed.')
