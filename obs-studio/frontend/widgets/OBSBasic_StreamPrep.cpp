/*
 * Stream Setup: preset lokal (judul, deskripsi, thumbnail, kategori, dll).
 * Tidak ada yang dikirim ke YouTube. Hanya server dan stream key yang
 * diterapkan ke Settings > Stream, sisanya disalin manual oleh pengguna.
 */

#include "OBSBasic.hpp"

#include <dialogs/OBSStreamPrep.hpp>

#include <QMessageBox>

#include <cstring>

void OBSBasic::on_actionStreamPrep_triggered()
{
	const QString dir = QString::fromStdString(GetCurrentProfile().path.u8string());

	OBSStreamPrep dlg(dir, StreamingActive(), this);

	connect(&dlg, &OBSStreamPrep::ApplyStreamKey, this, [this, &dlg](const QString &server, const QString &key) {
		if (StreamingActive()) {
			QMessageBox::information(&dlg, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Apply.Busy"));
			return;
		}

		obs_service_t *svc = GetService();
		const char *type = svc ? obs_service_get_type(svc) : nullptr;
		bool custom = type && strcmp(type, "rtmp_custom") == 0;
		bool common = type && strcmp(type, "rtmp_common") == 0;

		if (!custom && !common) {
			QMessageBox::information(&dlg, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Apply.Unsupported"));
			return;
		}

		OBSDataAutoRelease settings = obs_data_create();
		OBSDataAutoRelease old = obs_service_get_settings(svc);
		obs_data_apply(settings, old);

		if (custom && !server.trimmed().isEmpty())
			obs_data_set_string(settings, "server", server.trimmed().toUtf8().constData());
		obs_data_set_string(settings, "key", key.trimmed().toUtf8().constData());

		obs_service_update(svc, settings);
		SaveService();

		QMessageBox::information(&dlg, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Apply.Done"));
	});

	dlg.exec();
}
