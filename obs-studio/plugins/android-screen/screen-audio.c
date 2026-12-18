/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * 系统内录接收端（AudioPlaybackCapture → Java nativeOnPcm → obs_source_output_audio）。
 *
 * 接收端分两类：
 *   - screen   : 屏幕采集源（android_screen_capture），最多一个（OBS_SOURCE_DO_NOT_DUPLICATE）。
 *   - dedicated: 系统音频输出采集源（android_audio_output，即 Desktop Audio 默认设备），可多个。
 *
 * 只要存在 dedicated 接收端，PCM 就只发给 dedicated，不再发给 screen，避免
 * Desktop Audio 与屏幕采集同时开启时同一段声音在混音器里出现两次。
 * dedicated 全部离开后，screen 接收端自动恢复收声。
 *
 * 同一时刻只有一路 AudioRecord（由 ObsProjectionAudio 持有），所有接收端共享它。
 */

#include "screen-jni.h"

#include "screen-audio.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include <obs-android.h>
#include <util/platform.h>

#define MAX_SINKS 4

struct audio_sink {
	obs_source_t *source; /* 持有一份引用 */
	bool dedicated;
};

/* 锁序：lifecycle_mx → audio_mx。回调线程仅短持 audio_mx，永不持 lifecycle_mx。
 * 持有 audio_mx 时绝不调用 JNI（JNI 回调线程会先拿 callback 锁再拿 audio_mx）。 */
static pthread_mutex_t audio_lifecycle_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t audio_mx = PTHREAD_MUTEX_INITIALIZER;

static struct audio_sink sinks[MAX_SINKS];
static bool audio_active = false;
static uint32_t audio_rate = 0;
static uint64_t audio_pushes = 0;
static uint64_t audio_frames_total = 0;
static uint64_t audio_ts = 0;
static uint32_t audio_ts_rate = 0;
static int audio_peak_win = 0;
static int audio_peak_all = 0;
static bool audio_nonzero_logged = false;

/* 以下几个只在 audio_mx 持有时调用 */
static int sink_find_locked(obs_source_t *source)
{
	for (int i = 0; i < MAX_SINKS; i++) {
		if (sinks[i].source == source)
			return i;
	}
	return -1;
}

static int sink_count_locked(bool *any_dedicated, bool *any_screen)
{
	int n = 0;
	bool ded = false, scr = false;
	for (int i = 0; i < MAX_SINKS; i++) {
		if (!sinks[i].source)
			continue;
		n++;
		if (sinks[i].dedicated)
			ded = true;
		else
			scr = true;
	}
	if (any_dedicated)
		*any_dedicated = ded;
	if (any_screen)
		*any_screen = scr;
	return n;
}

static void screen_audio_on_pcm(const int16_t *pcm, uint32_t frames, uint32_t sample_rate, uint32_t channels,
				void *param)
{
	UNUSED_PARAMETER(param);
	if (!pcm || frames == 0 || sample_rate == 0 || (channels != 1 && channels != 2))
		return;

	int peak = 0;
	const uint32_t samples = frames * channels;
	for (uint32_t i = 0; i < samples; i++) {
		const int v = (pcm[i] < 0) ? -(int)pcm[i] : (int)pcm[i];
		if (v > peak)
			peak = v;
	}

	const uint64_t now = os_gettime_ns();
	const uint64_t dur_ns = (uint64_t)frames * 1000000000ULL / (uint64_t)sample_rate;
	const uint64_t block_start = (now > dur_ns) ? (now - dur_ns) : now;

	obs_source_t *targets[MAX_SINKS] = {0};
	int target_count = 0;

	pthread_mutex_lock(&audio_mx);
	bool any_dedicated = false;
	sink_count_locked(&any_dedicated, NULL);
	for (int i = 0; i < MAX_SINKS; i++) {
		if (!sinks[i].source)
			continue;
		/* dedicated 优先：只要有它，screen 接收端不出声 */
		if (any_dedicated && !sinks[i].dedicated)
			continue;
		obs_source_t *ref = obs_source_get_ref(sinks[i].source);
		if (ref)
			targets[target_count++] = ref;
	}
	if (target_count == 0) {
		pthread_mutex_unlock(&audio_mx);
		return;
	}

	/* 若系统静音断流或采集切换导致与墙钟偏差超过 100 ms，则重对齐起点，防音画永久漂移。 */
	if (audio_ts == 0 || audio_ts_rate != sample_rate ||
	    block_start > audio_ts + 100000000ULL || audio_ts > block_start + 100000000ULL) {
		audio_ts = block_start;
		audio_ts_rate = sample_rate;
	}
	const uint64_t ts = audio_ts;
	audio_ts += dur_ns;

	if (peak > audio_peak_win)
		audio_peak_win = peak;
	if (peak > audio_peak_all)
		audio_peak_all = peak;

	const bool first_nonzero = (peak > 0 && !audio_nonzero_logged);
	if (first_nonzero)
		audio_nonzero_logged = true;

	audio_frames_total += frames;
	audio_pushes++;
	const uint64_t pushes = audio_pushes;
	const uint64_t total = audio_frames_total;
	const bool log_now = (pushes == 1 || (pushes % 200) == 0);
	const int win = audio_peak_win;
	const int all = audio_peak_all;
	if (log_now)
		audio_peak_win = 0;
	pthread_mutex_unlock(&audio_mx);

	struct obs_source_audio out = {0};
	out.data[0] = (const uint8_t *)pcm;
	out.frames = frames;
	out.format = AUDIO_FORMAT_16BIT;
	out.speakers = (channels == 1) ? SPEAKERS_MONO : SPEAKERS_STEREO;
	out.samples_per_sec = sample_rate;
	out.timestamp = ts;
	for (int i = 0; i < target_count; i++) {
		obs_source_output_audio(targets[i], &out);
		obs_source_release(targets[i]);
	}

	if (first_nonzero) {
		blog(LOG_INFO, "android-screen: 内录第一次量到非零样本（峰值 %d/32767，第 %llu 发）", peak,
		     (unsigned long long)pushes);
	}
	if (log_now) {
		blog(LOG_INFO,
		     "android-screen: 内录第 %llu 发（本批 %u 帧，累计 %llu 帧 ≈ %.2f 秒；这一窗峰值 %d，本场峰值 %d，满量程 32767）",
		     (unsigned long long)pushes, frames, (unsigned long long)total,
		     (double)total / (double)sample_rate, win, all);
	}
}

/* 在 audio_lifecycle_mx 内调用。把 source 登记为接收端；失败时返回 false 且不改动任何状态。 */
static bool sink_add(obs_source_t *source, bool dedicated)
{
	obs_source_t *ref = obs_source_get_ref(source);
	if (!ref)
		return false;

	pthread_mutex_lock(&audio_mx);
	const int existing = sink_find_locked(source);
	if (existing >= 0) {
		sinks[existing].dedicated = dedicated;
		pthread_mutex_unlock(&audio_mx);
		obs_source_release(ref);
		return true;
	}

	bool any_screen = false;
	sink_count_locked(NULL, &any_screen);
	if (!dedicated && any_screen) {
		pthread_mutex_unlock(&audio_mx);
		obs_source_release(ref);
		blog(LOG_WARNING, "android-screen: 已有另一屏幕采集源持有系统内录，本次不抢占其音频");
		return false;
	}

	int slot = -1;
	for (int i = 0; i < MAX_SINKS; i++) {
		if (!sinks[i].source) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		pthread_mutex_unlock(&audio_mx);
		obs_source_release(ref);
		blog(LOG_WARNING, "android-screen: 系统内录接收端已满（最多 %d 个）", MAX_SINKS);
		return false;
	}

	sinks[slot].source = ref;
	sinks[slot].dedicated = dedicated;
	if (!audio_active) {
		audio_ts = 0;
		audio_ts_rate = 0;
	}
	pthread_mutex_unlock(&audio_mx);
	return true;
}

/* 在 audio_lifecycle_mx 内调用。摘掉接收端，返回被摘掉的引用（调用者释放），并告知是否已无接收端。 */
static obs_source_t *sink_remove(obs_source_t *source, bool *now_empty)
{
	obs_source_t *removed = NULL;
	pthread_mutex_lock(&audio_mx);
	const int idx = sink_find_locked(source);
	if (idx >= 0) {
		removed = sinks[idx].source;
		sinks[idx].source = NULL;
		sinks[idx].dedicated = false;
	}
	if (now_empty)
		*now_empty = (sink_count_locked(NULL, NULL) == 0);
	pthread_mutex_unlock(&audio_mx);
	return removed;
}

static bool screen_audio_acquire_impl(obs_source_t *source, bool dedicated)
{
	pthread_mutex_lock(&audio_lifecycle_mx);

	/* Java 读线程若已因令牌被收回等原因退出，audio_active 就是陈旧的：先清掉再重起。 */
	if (audio_active && !screen_jni_audio_is_running()) {
		screen_jni_stop_audio();
		pthread_mutex_lock(&audio_mx);
		audio_active = false;
		pthread_mutex_unlock(&audio_mx);
	}

	if (!sink_add(source, dedicated)) {
		pthread_mutex_unlock(&audio_lifecycle_mx);
		return false;
	}

	bool started = audio_active;
	if (!audio_active) {
		uint32_t rate = 0, ch = 0;
		if (!screen_jni_start_audio(screen_audio_on_pcm, NULL, &rate, &ch)) {
			blog(LOG_WARNING,
			     "android-screen: 系统音频内录启动失败（详见宿主接口日志），本次采集将不包含系统声音");
		} else if (ch != 1 && ch != 2) {
			blog(LOG_WARNING, "android-screen: 系统内录返回 %u 声道，当前仅支持单声道或立体声，已跳过内录",
			     (unsigned)ch);
			screen_jni_stop_audio();
		} else {
			pthread_mutex_lock(&audio_mx);
			audio_rate = rate;
			audio_active = true;
			pthread_mutex_unlock(&audio_mx);
			started = true;
			blog(LOG_INFO, "android-screen: 系统音频内录已启动（%uHz，%u 声道，Java 直推模式）",
			     (unsigned)rate, (unsigned)ch);
		}
		if (!started) {
			obs_source_t *drop = sink_remove(source, NULL);
			if (drop)
				obs_source_release(drop);
		}
	}
	pthread_mutex_unlock(&audio_lifecycle_mx);
	return started;
}

bool screen_audio_acquire(obs_source_t *source)
{
	return screen_audio_acquire_impl(source, false);
}

bool screen_audio_acquire_dedicated(obs_source_t *source)
{
	return screen_audio_acquire_impl(source, true);
}

void screen_audio_release(obs_source_t *source)
{
	pthread_mutex_lock(&audio_lifecycle_mx);

	bool empty = false;
	obs_source_t *removed = sink_remove(source, &empty);
	if (!removed) {
		pthread_mutex_unlock(&audio_lifecycle_mx);
		return;
	}

	/* 还有别的接收端在用，AudioRecord 继续跑。 */
	if (!empty) {
		pthread_mutex_unlock(&audio_lifecycle_mx);
		obs_source_release(removed);
		return;
	}

	pthread_mutex_lock(&audio_mx);
	const bool was_active = audio_active;
	const uint64_t pushes = audio_pushes;
	const uint64_t total = audio_frames_total;
	const uint32_t rate = audio_rate;
	const int peak_all = audio_peak_all;
	audio_active = false;
	pthread_mutex_unlock(&audio_mx);

	if (was_active) {
		screen_jni_stop_audio();
		blog(LOG_INFO,
		     "android-screen: 系统音频内录已停止（共推送 %llu 次 / %llu 帧，约 %.2f 秒，历史峰值=%d/32767）",
		     (unsigned long long)pushes, (unsigned long long)total,
		     (double)total / (double)(rate ? rate : 1), peak_all);
	}

	pthread_mutex_lock(&audio_mx);
	audio_rate = 0;
	audio_pushes = 0;
	audio_frames_total = 0;
	audio_ts = 0;
	audio_ts_rate = 0;
	audio_peak_win = 0;
	audio_peak_all = 0;
	audio_nonzero_logged = false;
	pthread_mutex_unlock(&audio_mx);

	pthread_mutex_unlock(&audio_lifecycle_mx);
	obs_source_release(removed);
}
