// rlcd-workbench / 本地提示音（v0.1.5，docs/adr/0022）
//
// 本板没有蜂鸣器，出声只有一条路：ES8311 -> NS4150B（CTRL=GPIO46）-> 外接喇叭。
// 这一层只做「把一段 PCM 送去喇叭」，不做任何时间判断、不认设置项 ——
// 「该不该响」由 main.cpp 决定（ADR-0022 决策 §0 那棵判定树），
// 这一层回答的是「能不能响」。
#pragma once

#include <stdint.h>

namespace sound {

// setup() 里调一次。失败不致命：设备照常能用，只是不响。
// 返回 false 时 reason() 给出 ASCII 原因，串口会打出来。
bool begin();

// codec 是否可用。false 时 playChime() 直接返回 false。
bool ready();

// 播一声「嘀嘀」（两声共 kChimeToneMs*2 + kChimeGapMs 毫秒）。
// 未 ready、或上一次还没放完时返回 false —— 不排队、不复读。
// 阻塞到播完为止（约 150 ms），调用方在 loop() 里调，不占中断。
bool playChime();

// 播一段方波，时长毫秒。kSoundSelfTest 用。
bool playTone(uint16_t hz, uint32_t ms);

// ---- 输入通路（M13 第①步，docs/adr/0028）----
//
// 本板两颗 MEMS 麦 -> ES7210（I2C 0x40）-> 同一个 I2S_NUM_0 的 RX 通道。
// 这一层只回答「录不录得到」，不做 VAD、不做编码、不认「该不该录」——
// 后者与上传、ASR、切分一起属 M13 后续步骤。

// begin() 里 ES7210 是否建起来了。false 时 echoTest() 直接返回 false。
bool micReady();

// 回环自测：录 ms 毫秒，并打印两声道峰值。
// loopback=true（默认）边录边原样送喇叭——用耳朵确认「听见自己」；
// loopback=false 只录不放——**定增益必须用这个**：喇叭就在麦克风旁边，
// 开着播放会形成声反馈啸叫，峰值恒为满量程，量不出真实电平。
// gainDb < 0 时用 config.h 的 kVoiceMicGainDb，不必重烧即可现场试。
// 返回 false = 麦克风通路没通（看串口那行 [mic] 的原因）。
bool echoTest(uint32_t ms, float gainDb = -1.0f, bool loopback = true);

// 上一次 begin() 失败的原因（ASCII）。成功时返回 "ok"。
const char *reason();

}  // namespace sound
