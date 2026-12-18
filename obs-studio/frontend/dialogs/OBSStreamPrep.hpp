#pragma once

#include <QDateTime>
#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVector>

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

/*
 * Stream Setup: preset lokal untuk data siaran YouTube atau TikTok (judul, deskripsi, tag, thumbnail,
 * kategori, visibilitas, jadwal, audiens anak-anak, server dan stream key).
 *
 * Tidak ada koneksi ke akun YouTube. Data disimpan di berkas JSON dalam folder profil,
 * dan setiap kolom bisa disalin ke YouTube Studio. Server dan stream key bisa diterapkan
 * ke Settings > Stream lewat sinyal ApplyStreamKey().
 */
class OBSStreamPrep : public QDialog {
	Q_OBJECT

public:
	struct Preset {
		QString id;
		QString name;
		QString title;
		QString description;
		QString tags;
		QString thumbnail; /* nama berkas relatif terhadap folder penyimpanan, kosong = tanpa gambar */
		int category = 20; /* ID kategori YouTube, 20 = Gaming */
		int privacy = 0;   /* 0 publik, 1 tidak terdaftar, 2 pribadi */
		bool scheduled = false;
		QDateTime when;
		bool madeForKids = false;
		QString server;
		QString key;
		int platform = 0; /* 0 YouTube, 1 TikTok */
		QString topic;    /* topik LIVE TikTok (teks bebas) */
	};

	/* storageDir: folder tempat streamprep.json dan gambar thumbnail disimpan. */
	explicit OBSStreamPrep(const QString &storageDir, bool streamingActive, QWidget *parent = nullptr);
	~OBSStreamPrep() override;

	static constexpr int kTitleLimit = 100;
	static constexpr int kDescriptionLimit = 5000;
	static constexpr int kTagsLimit = 500;
	static constexpr int kTikTokTitleLimit = 32;
	static constexpr qint64 kThumbnailMaxBytes = 2 * 1024 * 1024;

	/* Dipakai juga oleh tes: baca dan tulis berkas JSON. */
	static bool LoadFile(const QString &path, QVector<Preset> &out, QString &lastId);
	static bool SaveFile(const QString &path, const QVector<Preset> &presets, const QString &lastId);

signals:
	/* Dipancarkan saat tombol "Terapkan ke Pengaturan Stream" ditekan. */
	void ApplyStreamKey(const QString &server, const QString &key);

private slots:
	void PresetChanged(int index);
	void NewPreset();
	void DeletePreset();
	void ChooseThumbnail();
	void RemoveThumbnail();
	void CopyField(int which);
	void ApplyClicked();
	void ToggleKeyVisible(bool visible);
	void OpenStudio();
	void ScheduleToggled(bool on);

public slots:
	void accept() override;
	void reject() override;

private:
	void BuildUi();
	void LoadEditor(const Preset &p);
	void StoreEditor();
	void RefreshPresetBox();
	void UpdateCounters();
	void UpdateThumbnailPreview();
	QString FullPath(const QString &fileName) const;
	QString NewId() const;
	QString SummaryText() const;
	void RememberRemoved(const QString &fileName);
	void UpdatePlatformUi();
	bool IsTikTok() const;
	int TitleLimit() const;

	QString dir;
	bool streaming;
	QVector<Preset> presets;
	int current = -1;
	bool loading = false;

	QStringList createdFiles; /* berkas thumbnail yang dibuat pada sesi ini */
	QStringList removedFiles; /* berkas yang dilepas dan boleh dihapus saat Simpan */

	QComboBox *presetBox = nullptr;
	QLineEdit *nameEdit = nullptr;
	QComboBox *platformBox = nullptr;
	QWidget *ytBox = nullptr;
	QWidget *ttBox = nullptr;
	QLineEdit *topicEdit = nullptr;
	QLineEdit *titleEdit = nullptr;
	QLabel *titleCount = nullptr;
	QPlainTextEdit *descEdit = nullptr;
	QLabel *descCount = nullptr;
	QLineEdit *tagsEdit = nullptr;
	QLabel *tagsCount = nullptr;
	QLabel *thumbPreview = nullptr;
	QLabel *thumbInfo = nullptr;
	QPushButton *thumbRemove = nullptr;
	QComboBox *categoryBox = nullptr;
	QComboBox *privacyBox = nullptr;
	QCheckBox *scheduleCheck = nullptr;
	QDateTimeEdit *whenEdit = nullptr;
	QComboBox *kidsBox = nullptr;
	QLineEdit *serverEdit = nullptr;
	QLineEdit *keyEdit = nullptr;
	QPushButton *applyButton = nullptr;
	QPushButton *deleteButton = nullptr;
	QLabel *statusLabel = nullptr;
};
