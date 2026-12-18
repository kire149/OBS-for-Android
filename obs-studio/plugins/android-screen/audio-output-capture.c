/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Audio Output Capture (android_audio_output)
 *
 * Source audio mandiri untuk suara sistem Android (AudioPlaybackCapture lewat
 * MediaProjection). Ini padanan "Desktop Audio" di OBS desktop: muncul sendiri di
 * mixer audio, tidak perlu source Screen Capture dan tidak perlu video.
 *
 * Sebelumnya suara sistem hanya bisa keluar lewat source Screen Capture, dan slot
 * Desktop Audio bawaan menunjuk ke "pulse_output_capture" yang tidak ada di Android,
 * jadi mixer tidak pernah menampilkan audio dari aplikasi lain.
 *
 * PCM datang dari ObsProjectionAudio (Java) → screen-audio.c → obs_source_output_audio.
 * Token MediaProjection dipakai bersama dengan Screen Capture (satu token per perangkat).
 *
 * Catatan sistem: aplikasi yang menolak dicapture (allowAudioPlaybackCapture=false,
 * sebagian aplikasi DRM/streaming, panggilan telepon) memang tetap senyap.
 */

#include "screen-jni.h"

#include "screen-audio.h"
#include "audio-output-capture.h"

#include <pthread.h>
#include <stdbool.h>

#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>

#include <obs-android.h>

#define AUDIO_OUT_RETRY_NS (1000ULL * 1000000ULL)
#define AUDIO_OUT_DEFAULT_DEVICE "default"

struct audio_output_source {
	obs_source_t *source;
	pthread_mutex_t mx;

	bool activated;      /* dipasang di activate, dicopot di deactivate (OBS juga men-tick source yang belum aktif) */
	bool started;        /* sudah terdaftar sebagai penerima PCM */
	bool consent_asked;  /* sudah minta izin pada aktivasi ini */
	bool auto_request;   /* minta izin berbagi layar otomatis saat aktif */
	uint64_t next_try_ns;
};

static const char *audio_output_getname(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("AudioOutputCapture");
}

static void audio_output_apply_settings(struct audio_output_source *c, obs_data_t *settings)
{
	const bool want = obs_data_get_bool(settings, "auto_request");
	if (want && !c->auto_request) {
		/* Baru dinyalakan: izinkan satu permintaan lagi pada tick berikutnya. */
		c->consent_asked = false;
		c->next_try_ns = 0;
	}
	c->auto_request = want;
}

static void *audio_output_create(obs_data_t *settings, obs_source_t *source)
{
	struct audio_output_source *c = bzalloc(sizeof(*c));
	if (pthread_mutex_init(&c->mx, NULL) != 0) {
		bfree(c);
		return NULL;
	}
	c->source = source;
	screen_projection_ref();
	audio_output_apply_settings(c, settings);
	return c;
}

static void audio_output_stop_locked(struct audio_output_source *c)
{
	if (c->started) {
		screen_audio_release(c->source);
		c->started = false;
	}
}

static void audio_output_destroy(void *data)
{
	struct audio_output_source *c = data;

	pthread_mutex_lock(&c->mx);
	audio_output_stop_locked(c);
	pthread_mutex_unlock(&c->mx);

	screen_projection_unref();

	pthread_mutex_destroy(&c->mx);
	bfree(c);
}

static void audio_output_update(void *data, obs_data_t *settings)
{
	struct audio_output_source *c = data;
	pthread_mutex_lock(&c->mx);
	audio_output_apply_settings(c, settings);
	pthread_mutex_unlock(&c->mx);
}

static void audio_output_try_start_locked(struct audio_output_source *c)
{
	if (!c->activated)
		return;

	if (!screen_jni_has_consent()) {
		if (!obs_android_screen_ready())
			return;
		/* Satu kali per aktivasi. Setelah ditolak atau dicabut, pengguna bisa
		 * menekan tombol di properti untuk meminta ulang. */
		if (c->auto_request && !c->consent_asked) {
			c->consent_asked = true;
			const int r = obs_android_screen_request_consent();
			if (r > 0)
				blog(LOG_INFO,
				     "android-screen: Audio Output Capture meminta izin berbagi layar (hasil=%d)", r);
			else if (r < 0)
				blog(LOG_WARNING, "android-screen: Audio Output Capture gagal meminta izin (%d)", r);
		}
		return;
	}

	c->started = screen_audio_acquire_dedicated(c->source);
	if (c->started)
		c->consent_asked = false;
}

static void audio_output_activate(void *data)
{
	struct audio_output_source *c = data;
	pthread_mutex_lock(&c->mx);
	c->activated = true;
	c->consent_asked = false;
	c->next_try_ns = 0;
	audio_output_try_start_locked(c);
	pthread_mutex_unlock(&c->mx);
}

static void audio_output_deactivate(void *data)
{
	struct audio_output_source *c = data;
	pthread_mutex_lock(&c->mx);
	c->activated = false;
	audio_output_stop_locked(c);
	pthread_mutex_unlock(&c->mx);
}

/* Dipanggil tiap frame; dibatasi 1 Hz. Menangani izin yang baru diberikan, dan
 * token yang dicabut sistem saat source masih aktif. */
static void audio_output_tick(void *data, float seconds)
{
	UNUSED_PARAMETER(seconds);
	struct audio_output_source *c = data;

	const uint64_t now = os_gettime_ns();
	pthread_mutex_lock(&c->mx);
	if (!c->activated || now < c->next_try_ns) {
		pthread_mutex_unlock(&c->mx);
		return;
	}
	c->next_try_ns = now + AUDIO_OUT_RETRY_NS;

	if (c->started && (!screen_jni_has_consent() || !screen_jni_audio_is_running())) {
		blog(LOG_INFO, "android-screen: Audio Output Capture berhenti karena token proyeksi hilang");
		audio_output_stop_locked(c);
		/* Pengguna baru saja menghentikan berbagi: jangan langsung memunculkan dialog lagi. */
		c->consent_asked = true;
	}

	if (!c->started)
		audio_output_try_start_locked(c);
	pthread_mutex_unlock(&c->mx);
}

static void audio_output_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "device_id", AUDIO_OUT_DEFAULT_DEVICE);
	obs_data_set_default_bool(settings, "auto_request", true);
}

static bool on_audio_output_request_consent(obs_properties_t *props, obs_property_t *property, void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(property);
	struct audio_output_source *c = data;

	const int r = obs_android_screen_request_consent();
	if (c && r >= 0) {
		/* r == 0: token sudah ada. r > 0: dialog sedang tampil. Keduanya ditangani tick. */
		pthread_mutex_lock(&c->mx);
		c->consent_asked = true;
		c->next_try_ns = 0;
		pthread_mutex_unlock(&c->mx);
	}
	return false;
}

/* Nilai `data` boleh NULL: libobs dan frontend memanggil get_properties(NULL) untuk
 * menghitung daftar perangkat (HasAudioDevices, Pengaturan > Audio). */
static obs_properties_t *audio_output_properties(void *data)
{
	obs_properties_t *props = obs_properties_create();

	/* "device_id" harus ada dan berisi minimal satu item. Frontend memakainya untuk
	 * memutuskan apakah slot Desktop Audio bisa dibuat dan untuk mengisi pilihan di
	 * Pengaturan > Audio. */
	obs_property_t *dev = obs_properties_add_list(props, "device_id", obs_module_text("AudioOutput.Device"),
						      OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(dev, obs_module_text("AudioOutput.DeviceDefault"), AUDIO_OUT_DEFAULT_DEVICE);

	obs_properties_add_text(props, "info", obs_module_text("AudioOutput.Info"), OBS_TEXT_INFO);

	obs_property_t *autoreq =
		obs_properties_add_bool(props, "auto_request", obs_module_text("AudioOutput.AutoRequest"));
	obs_property_set_long_description(autoreq, obs_module_text("AudioOutput.AutoRequest.Description"));

	obs_properties_add_button2(props, "request_consent", obs_module_text("RequestConsent"),
				   on_audio_output_request_consent, data);

	return props;
}

struct obs_source_info android_audio_output_info = {
	.id = "android_audio_output",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE,
	.get_name = audio_output_getname,
	.create = audio_output_create,
	.destroy = audio_output_destroy,
	.update = audio_output_update,
	.activate = audio_output_activate,
	.deactivate = audio_output_deactivate,
	.video_tick = audio_output_tick,
	.get_defaults = audio_output_defaults,
	.get_properties = audio_output_properties,
	.icon_type = OBS_ICON_TYPE_AUDIO_OUTPUT,
};
