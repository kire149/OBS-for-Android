#include "OBSStreamPrep.hpp"

#include <OBSApp.hpp>

#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include "moc_OBSStreamPrep.cpp"

namespace {

constexpr const char *kFileName = "streamprep.json";
constexpr int kPreviewWidth = 256;
constexpr int kPreviewHeight = 144;

/* ID kategori resmi YouTube Data API (videoCategories). Nama dibiarkan bahasa Inggris
 * karena sama dengan yang tampil di API dan banyak antarmuka YouTube Studio. */
struct Category {
	int id;
	const char *name;
};
const Category kCategories[] = {
	{1, "Film & Animation"},    {2, "Autos & Vehicles"},     {10, "Music"},
	{15, "Pets & Animals"},     {17, "Sports"},              {19, "Travel & Events"},
	{20, "Gaming"},             {22, "People & Blogs"},      {23, "Comedy"},
	{24, "Entertainment"},      {25, "News & Politics"},     {26, "Howto & Style"},
	{27, "Education"},          {28, "Science & Technology"}, {29, "Nonprofits & Activism"},
};

QDateTime DefaultWhen()
{
	QDateTime t = QDateTime::currentDateTime().addSecs(3600);
	QTime tm = t.time();
	t.setTime(QTime(tm.hour(), (tm.minute() / 5) * 5));
	return t;
}

QString HumanSize(qint64 bytes)
{
	if (bytes >= 1024 * 1024)
		return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 2) + " MB";
	return QString::number(double(bytes) / 1024.0, 'f', 0) + " KB";
}

QJsonObject ToJson(const OBSStreamPrep::Preset &p)
{
	QJsonObject o;
	o["id"] = p.id;
	o["name"] = p.name;
	o["title"] = p.title;
	o["description"] = p.description;
	o["tags"] = p.tags;
	o["thumbnail"] = p.thumbnail;
	o["category"] = p.category;
	o["privacy"] = p.privacy;
	o["scheduled"] = p.scheduled;
	o["when"] = p.when.isValid() ? p.when.toString(Qt::ISODate) : QString();
	o["made_for_kids"] = p.madeForKids;
	o["server"] = p.server;
	o["key"] = p.key;
	o["platform"] = p.platform;
	o["topic"] = p.topic;
	return o;
}

OBSStreamPrep::Preset FromJson(const QJsonObject &o)
{
	OBSStreamPrep::Preset p;
	p.id = o["id"].toString();
	p.name = o["name"].toString();
	p.title = o["title"].toString();
	p.description = o["description"].toString();
	p.tags = o["tags"].toString();
	p.thumbnail = o["thumbnail"].toString();
	p.category = o["category"].toInt(20);
	p.privacy = qBound(0, o["privacy"].toInt(0), 2);
	p.scheduled = o["scheduled"].toBool(false);
	p.when = QDateTime::fromString(o["when"].toString(), Qt::ISODate);
	p.madeForKids = o["made_for_kids"].toBool(false);
	p.server = o["server"].toString();
	p.key = o["key"].toString();
	p.platform = qBound(0, o["platform"].toInt(0), 1);
	p.topic = o["topic"].toString();
	return p;
}

} // namespace

bool OBSStreamPrep::LoadFile(const QString &path, QVector<Preset> &out, QString &lastId)
{
	out.clear();
	lastId.clear();

	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return false;

	QJsonParseError err;
	const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject())
		return false;

	const QJsonObject root = doc.object();
	lastId = root["last"].toString();
	const QJsonArray arr = root["presets"].toArray();
	for (int i = 0; i < arr.size(); ++i) {
		const QJsonValue v = arr.at(i);
		if (!v.isObject())
			continue;
		Preset p = FromJson(v.toObject());
		if (p.id.isEmpty())
			continue;
		out.push_back(p);
	}
	return true;
}

bool OBSStreamPrep::SaveFile(const QString &path, const QVector<Preset> &presets, const QString &lastId)
{
	QJsonArray arr;
	for (const Preset &p : presets)
		arr.push_back(ToJson(p));

	QJsonObject root;
	root["version"] = 1;
	root["last"] = lastId;
	root["presets"] = arr;

	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
	return f.commit();
}

OBSStreamPrep::OBSStreamPrep(const QString &storageDir, bool streamingActive, QWidget *parent)
	: QDialog(parent),
	  dir(storageDir),
	  streaming(streamingActive)
{
	setWindowTitle(QTStr("StreamPrep.Title"));

	QString lastId;
	LoadFile(FullPath(kFileName), presets, lastId);

	if (presets.isEmpty()) {
		Preset p;
		p.id = NewId();
		p.name = QTStr("StreamPrep.Preset.Default").arg(1);
		p.when = DefaultWhen();
		presets.push_back(p);
	}

	for (Preset &p : presets) {
		if (!p.when.isValid())
			p.when = DefaultWhen();
	}

	current = 0;
	for (int i = 0; i < presets.size(); ++i) {
		if (presets[i].id == lastId) {
			current = i;
			break;
		}
	}

	BuildUi();

	loading = true;
	RefreshPresetBox();
	presetBox->setCurrentIndex(current);
	loading = false;
	LoadEditor(presets[current]);
}

OBSStreamPrep::~OBSStreamPrep() = default;

QString OBSStreamPrep::FullPath(const QString &fileName) const
{
	return dir.isEmpty() ? fileName : (dir + "/" + fileName);
}

QString OBSStreamPrep::NewId() const
{
	return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void OBSStreamPrep::BuildUi()
{
	auto *outer = new QVBoxLayout(this);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	outer->addWidget(scroll, 1);

	auto *content = new QWidget(scroll);
	scroll->setWidget(content);
	auto *form = new QFormLayout(content);
	form->setRowWrapPolicy(QFormLayout::WrapAllRows);

	auto *intro = new QLabel(QTStr("StreamPrep.Intro"), content);
	intro->setWordWrap(true);
	form->addRow(intro);

	/* Preset */
	presetBox = new QComboBox(content);
	auto *newButton = new QPushButton(QTStr("StreamPrep.Preset.New"), content);
	deleteButton = new QPushButton(QTStr("Delete"), content);
	auto *presetRow = new QHBoxLayout();
	presetRow->addWidget(presetBox, 1);
	presetRow->addWidget(newButton);
	presetRow->addWidget(deleteButton);
	form->addRow(QTStr("StreamPrep.Preset"), presetRow);

	nameEdit = new QLineEdit(content);
	form->addRow(QTStr("StreamPrep.Preset.Name"), nameEdit);

	/* Platform */
	platformBox = new QComboBox(content);
	platformBox->addItem(QTStr("StreamPrep.Platform.YouTube"), 0);
	platformBox->addItem(QTStr("StreamPrep.Platform.TikTok"), 1);
	form->addRow(QTStr("StreamPrep.Platform"), platformBox);

	/* Judul */
	titleEdit = new QLineEdit(content);
	titleEdit->setMaxLength(kTitleLimit);
	auto *titleCopy = new QPushButton(QTStr("Copy"), content);
	auto *titleRow = new QHBoxLayout();
	titleRow->addWidget(titleEdit, 1);
	titleRow->addWidget(titleCopy);
	form->addRow(QTStr("StreamPrep.VideoTitle"), titleRow);
	titleCount = new QLabel(content);
	titleCount->setAlignment(Qt::AlignRight);
	form->addRow(titleCount);

	/* Thumbnail / cover */
	thumbPreview = new QLabel(content);
	thumbPreview->setFixedSize(kPreviewWidth, kPreviewHeight);
	thumbPreview->setAlignment(Qt::AlignCenter);
	thumbPreview->setFrameShape(QFrame::Box);
	auto *thumbChoose = new QPushButton(QTStr("StreamPrep.Thumbnail.Choose"), content);
	thumbRemove = new QPushButton(QTStr("StreamPrep.Thumbnail.Remove"), content);
	thumbInfo = new QLabel(content);
	thumbInfo->setWordWrap(true);
	auto *thumbButtons = new QVBoxLayout();
	thumbButtons->addWidget(thumbChoose);
	thumbButtons->addWidget(thumbRemove);
	thumbButtons->addStretch(1);
	auto *thumbRow = new QHBoxLayout();
	thumbRow->addWidget(thumbPreview);
	thumbRow->addLayout(thumbButtons, 1);
	form->addRow(QTStr("StreamPrep.Thumbnail"), thumbRow);
	form->addRow(thumbInfo);

	/* Bagian khusus YouTube */
	ytBox = new QWidget(content);
	auto *yf = new QFormLayout(ytBox);
	yf->setContentsMargins(0, 0, 0, 0);
	yf->setRowWrapPolicy(QFormLayout::WrapAllRows);

	descEdit = new QPlainTextEdit(ytBox);
	descEdit->setMinimumHeight(140);
	auto *descCopy = new QPushButton(QTStr("Copy"), ytBox);
	auto *descRow = new QHBoxLayout();
	descRow->addWidget(descEdit, 1);
	descRow->addWidget(descCopy, 0, Qt::AlignTop);
	yf->addRow(QTStr("StreamPrep.Description"), descRow);
	descCount = new QLabel(ytBox);
	descCount->setAlignment(Qt::AlignRight);
	yf->addRow(descCount);

	tagsEdit = new QLineEdit(ytBox);
	tagsEdit->setMaxLength(kTagsLimit);
	auto *tagsCopy = new QPushButton(QTStr("Copy"), ytBox);
	auto *tagsRow = new QHBoxLayout();
	tagsRow->addWidget(tagsEdit, 1);
	tagsRow->addWidget(tagsCopy);
	yf->addRow(QTStr("StreamPrep.Tags"), tagsRow);
	tagsCount = new QLabel(ytBox);
	tagsCount->setAlignment(Qt::AlignRight);
	yf->addRow(tagsCount);

	categoryBox = new QComboBox(ytBox);
	for (const Category &c : kCategories)
		categoryBox->addItem(QString::fromUtf8(c.name), c.id);
	yf->addRow(QTStr("StreamPrep.Category"), categoryBox);

	privacyBox = new QComboBox(ytBox);
	privacyBox->addItem(QTStr("StreamPrep.Privacy.Public"), 0);
	privacyBox->addItem(QTStr("StreamPrep.Privacy.Unlisted"), 1);
	privacyBox->addItem(QTStr("StreamPrep.Privacy.Private"), 2);
	yf->addRow(QTStr("StreamPrep.Privacy"), privacyBox);

	scheduleCheck = new QCheckBox(QTStr("StreamPrep.Schedule"), ytBox);
	whenEdit = new QDateTimeEdit(ytBox);
	whenEdit->setCalendarPopup(true);
	whenEdit->setDisplayFormat("yyyy-MM-dd HH:mm");
	whenEdit->setEnabled(false);
	yf->addRow(scheduleCheck);
	yf->addRow(whenEdit);

	kidsBox = new QComboBox(ytBox);
	kidsBox->addItem(QTStr("StreamPrep.Kids.No"), 0);
	kidsBox->addItem(QTStr("StreamPrep.Kids.Yes"), 1);
	yf->addRow(QTStr("StreamPrep.Kids"), kidsBox);
	form->addRow(ytBox);

	/* Bagian khusus TikTok */
	ttBox = new QWidget(content);
	auto *tf = new QFormLayout(ttBox);
	tf->setContentsMargins(0, 0, 0, 0);
	tf->setRowWrapPolicy(QFormLayout::WrapAllRows);
	topicEdit = new QLineEdit(ttBox);
	auto *topicCopy = new QPushButton(QTStr("Copy"), ttBox);
	auto *topicRow = new QHBoxLayout();
	topicRow->addWidget(topicEdit, 1);
	topicRow->addWidget(topicCopy);
	tf->addRow(QTStr("StreamPrep.Topic"), topicRow);
	auto *ttNote = new QLabel(QTStr("StreamPrep.TikTok.Note"), ttBox);
	ttNote->setWordWrap(true);
	tf->addRow(ttNote);
	form->addRow(ttBox);

	/* Server dan stream key */
	serverEdit = new QLineEdit(content);
	serverEdit->setPlaceholderText("rtmp://a.rtmp.youtube.com/live2");
	form->addRow(QTStr("StreamPrep.Server"), serverEdit);

	keyEdit = new QLineEdit(content);
	keyEdit->setEchoMode(QLineEdit::Password);
	auto *showKey = new QCheckBox(QTStr("StreamPrep.Key.Show"), content);
	auto *keyRow = new QHBoxLayout();
	keyRow->addWidget(keyEdit, 1);
	keyRow->addWidget(showKey);
	form->addRow(QTStr("StreamPrep.Key"), keyRow);

	applyButton = new QPushButton(QTStr("StreamPrep.Apply"), content);
	if (streaming) {
		applyButton->setEnabled(false);
		applyButton->setToolTip(QTStr("StreamPrep.Apply.Busy"));
	}
	form->addRow(applyButton);

	/* Aksi umum */
	auto *copyAll = new QPushButton(QTStr("StreamPrep.Copy.All"), content);
	auto *openStudio = new QPushButton(QTStr("StreamPrep.OpenStudio"), content);
	form->addRow(copyAll);
	form->addRow(openStudio);

	statusLabel = new QLabel(content);
	statusLabel->setWordWrap(true);
	form->addRow(statusLabel);

	/* Tombol bawah */
	auto *buttons = new QDialogButtonBox(this);
	QPushButton *saveButton = buttons->addButton(QTStr("Save"), QDialogButtonBox::AcceptRole);
	buttons->addButton(QTStr("Cancel"), QDialogButtonBox::RejectRole);
	saveButton->setDefault(true);
	outer->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::accepted, this, &OBSStreamPrep::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &OBSStreamPrep::reject);

	/* Sambungan sinyal */
	connect(presetBox, &QComboBox::currentIndexChanged, this, &OBSStreamPrep::PresetChanged);
	connect(newButton, &QPushButton::clicked, this, &OBSStreamPrep::NewPreset);
	connect(deleteButton, &QPushButton::clicked, this, &OBSStreamPrep::DeletePreset);
	connect(thumbChoose, &QPushButton::clicked, this, &OBSStreamPrep::ChooseThumbnail);
	connect(thumbRemove, &QPushButton::clicked, this, &OBSStreamPrep::RemoveThumbnail);
	connect(titleCopy, &QPushButton::clicked, this, [this] { CopyField(0); });
	connect(descCopy, &QPushButton::clicked, this, [this] { CopyField(1); });
	connect(topicCopy, &QPushButton::clicked, this, [this] { CopyField(4); });
	connect(platformBox, &QComboBox::currentIndexChanged, this, [this] {
		if (loading)
			return;
		UpdatePlatformUi();
		UpdateCounters();
		UpdateThumbnailPreview();
	});
	connect(tagsCopy, &QPushButton::clicked, this, [this] { CopyField(2); });
	connect(copyAll, &QPushButton::clicked, this, [this] { CopyField(3); });
	connect(openStudio, &QPushButton::clicked, this, &OBSStreamPrep::OpenStudio);
	connect(applyButton, &QPushButton::clicked, this, &OBSStreamPrep::ApplyClicked);
	connect(showKey, &QCheckBox::toggled, this, &OBSStreamPrep::ToggleKeyVisible);
	connect(scheduleCheck, &QCheckBox::toggled, this, &OBSStreamPrep::ScheduleToggled);
	connect(titleEdit, &QLineEdit::textChanged, this, &OBSStreamPrep::UpdateCounters);
	connect(tagsEdit, &QLineEdit::textChanged, this, &OBSStreamPrep::UpdateCounters);
	connect(descEdit, &QPlainTextEdit::textChanged, this, [this] {
		if (descEdit->toPlainText().size() > kDescriptionLimit) {
			const QSignalBlocker block(descEdit);
			descEdit->setPlainText(descEdit->toPlainText().left(kDescriptionLimit));
			descEdit->moveCursor(QTextCursor::End);
		}
		UpdateCounters();
	});
	connect(nameEdit, &QLineEdit::textEdited, this, [this](const QString &text) {
		if (loading || current < 0 || current >= presets.size())
			return;
		presets[current].name = text;
		const QSignalBlocker block(presetBox);
		presetBox->setItemText(current, text.isEmpty() ? QTStr("StreamPrep.Preset.Default").arg(current + 1)
							       : text);
	});
}

void OBSStreamPrep::RefreshPresetBox()
{
	const QSignalBlocker block(presetBox);
	presetBox->clear();
	for (int i = 0; i < presets.size(); ++i) {
		const QString &n = presets[i].name;
		presetBox->addItem(n.isEmpty() ? QTStr("StreamPrep.Preset.Default").arg(i + 1) : n);
	}
}

void OBSStreamPrep::LoadEditor(const Preset &p)
{
	loading = true;

	nameEdit->setText(p.name);
	platformBox->setCurrentIndex(p.platform == 1 ? 1 : 0);
	topicEdit->setText(p.topic);
	titleEdit->setText(p.title);
	descEdit->setPlainText(p.description);
	tagsEdit->setText(p.tags);

	const int catIndex = categoryBox->findData(p.category);
	categoryBox->setCurrentIndex(catIndex >= 0 ? catIndex : categoryBox->findData(20));
	privacyBox->setCurrentIndex(qBound(0, p.privacy, privacyBox->count() - 1));
	scheduleCheck->setChecked(p.scheduled);
	whenEdit->setEnabled(p.scheduled);
	whenEdit->setDateTime(p.when.isValid() ? p.when : DefaultWhen());
	kidsBox->setCurrentIndex(p.madeForKids ? 1 : 0);
	serverEdit->setText(p.server);
	keyEdit->setText(p.key);

	loading = false;

	UpdatePlatformUi();
	UpdateCounters();
	UpdateThumbnailPreview();
	deleteButton->setEnabled(true);
}

void OBSStreamPrep::StoreEditor()
{
	if (current < 0 || current >= presets.size())
		return;

	Preset &p = presets[current];
	p.name = nameEdit->text().trimmed();
	p.title = titleEdit->text();
	p.description = descEdit->toPlainText();
	p.tags = tagsEdit->text();
	p.category = categoryBox->currentData().toInt();
	p.privacy = privacyBox->currentData().toInt();
	p.scheduled = scheduleCheck->isChecked();
	p.when = whenEdit->dateTime();
	p.madeForKids = kidsBox->currentData().toInt() == 1;
	p.server = serverEdit->text().trimmed();
	p.key = keyEdit->text().trimmed();
	p.platform = platformBox->currentData().toInt();
	p.topic = topicEdit->text().trimmed();
}

bool OBSStreamPrep::IsTikTok() const
{
	return platformBox && platformBox->currentData().toInt() == 1;
}

int OBSStreamPrep::TitleLimit() const
{
	return IsTikTok() ? kTikTokTitleLimit : kTitleLimit;
}

void OBSStreamPrep::UpdatePlatformUi()
{
	const bool tt = IsTikTok();
	ytBox->setVisible(!tt);
	ttBox->setVisible(tt);
	serverEdit->setPlaceholderText(tt ? QString("rtmp://...") : QString("rtmp://a.rtmp.youtube.com/live2"));
}

void OBSStreamPrep::UpdateCounters()
{
	if (!titleCount)
		return;
	titleCount->setText(QTStr("StreamPrep.Counter").arg(titleEdit->text().size()).arg(TitleLimit()));
	titleCount->setStyleSheet(titleEdit->text().size() > TitleLimit() ? "color: #d33;" : QString());
	descCount->setText(QTStr("StreamPrep.Counter").arg(descEdit->toPlainText().size()).arg(kDescriptionLimit));
	tagsCount->setText(QTStr("StreamPrep.Counter").arg(tagsEdit->text().size()).arg(kTagsLimit));
}

void OBSStreamPrep::UpdateThumbnailPreview()
{
	thumbInfo->clear();
	thumbPreview->setPixmap(QPixmap());

	const QString file = (current >= 0 && current < presets.size()) ? presets[current].thumbnail : QString();
	thumbRemove->setEnabled(!file.isEmpty());
	if (file.isEmpty()) {
		thumbPreview->setText(QTStr("StreamPrep.Thumbnail.None"));
		return;
	}

	const QString path = FullPath(file);
	QImageReader reader(path);
	reader.setAutoTransform(true);
	const QSize size = reader.size();
	if (!size.isValid()) {
		thumbPreview->setText(QTStr("StreamPrep.Thumbnail.Error"));
		return;
	}

	QSize scaled = size;
	scaled.scale(kPreviewWidth, kPreviewHeight, Qt::KeepAspectRatio);
	reader.setScaledSize(scaled);
	const QImage img = reader.read();
	if (img.isNull()) {
		thumbPreview->setText(QTStr("StreamPrep.Thumbnail.Error"));
		return;
	}
	thumbPreview->setPixmap(QPixmap::fromImage(img));

	const qint64 bytes = QFile(path).size();
	QString info = QTStr("StreamPrep.Thumbnail.Info").arg(size.width()).arg(size.height()).arg(HumanSize(bytes));
	if (IsTikTok()) {
		thumbInfo->setText(info);
		return;
	}
	if (bytes > kThumbnailMaxBytes)
		info += "\n" + QTStr("StreamPrep.Thumbnail.TooBig");
	/* 16:9 dengan toleransi kecil */
	if (qAbs(double(size.width()) / double(size.height()) - 16.0 / 9.0) > 0.02)
		info += "\n" + QTStr("StreamPrep.Thumbnail.NotWide");
	thumbInfo->setText(info);
}

void OBSStreamPrep::PresetChanged(int index)
{
	if (loading || index < 0 || index >= presets.size() || index == current)
		return;
	StoreEditor();
	current = index;
	LoadEditor(presets[current]);
}

void OBSStreamPrep::NewPreset()
{
	StoreEditor();

	Preset p;
	p.id = NewId();
	p.name = QTStr("StreamPrep.Preset.Default").arg(int(presets.size()) + 1);
	p.when = DefaultWhen();
	if (current >= 0 && current < presets.size()) {
		/* Server dan stream key biasanya sama untuk satu kanal. */
		p.platform = presets[current].platform;
		if (p.platform == 0) {
			p.server = presets[current].server;
			p.key = presets[current].key;
		}
	}
	presets.push_back(p);
	current = presets.size() - 1;

	loading = true;
	RefreshPresetBox();
	presetBox->setCurrentIndex(current);
	loading = false;
	LoadEditor(presets[current]);
}

void OBSStreamPrep::DeletePreset()
{
	if (current < 0 || current >= presets.size())
		return;

	const QString label = presets[current].name.isEmpty() ? presetBox->currentText() : presets[current].name;
	const auto answer = QMessageBox::question(this, QTStr("StreamPrep.Title"),
						  QTStr("StreamPrep.Preset.DeleteConfirm").arg(label));
	if (answer != QMessageBox::Yes)
		return;

	RememberRemoved(presets[current].thumbnail);

	if (presets.size() == 1) {
		/* Selalu sisakan satu preset: kosongkan saja. */
		Preset p;
		p.id = NewId();
		p.name = QTStr("StreamPrep.Preset.Default").arg(1);
		p.when = DefaultWhen();
		presets[0] = p;
		current = 0;
	} else {
		presets.removeAt(current);
		current = qMin(current, presets.size() - 1);
	}

	loading = true;
	RefreshPresetBox();
	presetBox->setCurrentIndex(current);
	loading = false;
	LoadEditor(presets[current]);
}

void OBSStreamPrep::RememberRemoved(const QString &fileName)
{
	if (!fileName.isEmpty() && !removedFiles.contains(fileName))
		removedFiles << fileName;
}

void OBSStreamPrep::ChooseThumbnail()
{
	if (current < 0 || current >= presets.size())
		return;

	const QString picked = QFileDialog::getOpenFileName(this, QTStr("StreamPrep.Thumbnail.Choose"), QString(),
							    QTStr("StreamPrep.Thumbnail.Filter"));
	if (picked.isEmpty())
		return;

	/* Di Android hasilnya berupa URI content://, jadi baca lewat QFile lalu salin ke folder profil.
	 * Dengan begitu gambar tetap ada walau izin akses URI-nya hilang. */
	QFile src(picked);
	if (!src.open(QIODevice::ReadOnly)) {
		QMessageBox::warning(this, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Thumbnail.Error"));
		return;
	}
	const QByteArray data = src.readAll();
	src.close();

	QBuffer buffer;
	buffer.setData(data);
	buffer.open(QIODevice::ReadOnly);
	QImageReader reader(&buffer);
	QString ext = QString::fromLatin1(reader.format()).toLower();
	if (ext.isEmpty() || !reader.size().isValid()) {
		QMessageBox::warning(this, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Thumbnail.Error"));
		return;
	}
	if (ext == "jpeg")
		ext = "jpg";

	const QString name = QString("streamprep_%1.%2").arg(NewId()).arg(ext);
	QSaveFile dest(FullPath(name));
	if (!dest.open(QIODevice::WriteOnly) || dest.write(data) != data.size() || !dest.commit()) {
		QMessageBox::warning(this, QTStr("StreamPrep.Title"), QTStr("StreamPrep.Thumbnail.Error"));
		return;
	}

	createdFiles << name;
	RememberRemoved(presets[current].thumbnail);
	presets[current].thumbnail = name;
	UpdateThumbnailPreview();
}

void OBSStreamPrep::RemoveThumbnail()
{
	if (current < 0 || current >= presets.size())
		return;
	RememberRemoved(presets[current].thumbnail);
	presets[current].thumbnail.clear();
	UpdateThumbnailPreview();
}

QString OBSStreamPrep::SummaryText() const
{
	QStringList lines;
	lines << titleEdit->text();
	if (IsTikTok()) {
		if (!topicEdit->text().trimmed().isEmpty()) {
			lines << QString();
			lines << (QTStr("StreamPrep.Topic") + ": " + topicEdit->text());
		}
		return lines.join("\n");
	}
	lines << QString();
	lines << descEdit->toPlainText();
	if (!tagsEdit->text().trimmed().isEmpty()) {
		lines << QString();
		lines << (QTStr("StreamPrep.Tags") + ": " + tagsEdit->text());
	}
	lines << QString();
	lines << (QTStr("StreamPrep.Category") + ": " + categoryBox->currentText());
	lines << (QTStr("StreamPrep.Privacy") + ": " + privacyBox->currentText());
	if (scheduleCheck->isChecked())
		lines << (QTStr("StreamPrep.Schedule") + ": " + whenEdit->dateTime().toString("yyyy-MM-dd HH:mm"));
	lines << (QTStr("StreamPrep.Kids") + ": " + kidsBox->currentText());
	return lines.join("\n");
}

void OBSStreamPrep::CopyField(int which)
{
	QString text;
	switch (which) {
	case 0:
		text = titleEdit->text();
		break;
	case 1:
		text = descEdit->toPlainText();
		break;
	case 2:
		text = tagsEdit->text();
		break;
	case 4:
		text = topicEdit->text();
		break;
	default:
		text = SummaryText();
		break;
	}

	if (QClipboard *cb = QGuiApplication::clipboard())
		cb->setText(text);

	statusLabel->setText(QTStr("StreamPrep.Copied"));
	QTimer::singleShot(2500, this, [this] { statusLabel->clear(); });
}

void OBSStreamPrep::ApplyClicked()
{
	const QString server = serverEdit->text().trimmed();
	const QString key = keyEdit->text().trimmed();
	if (server.isEmpty() && key.isEmpty()) {
		statusLabel->setText(QTStr("StreamPrep.Apply.Empty"));
		return;
	}
	emit ApplyStreamKey(server, key);
}

void OBSStreamPrep::ToggleKeyVisible(bool visible)
{
	keyEdit->setEchoMode(visible ? QLineEdit::Normal : QLineEdit::Password);
}

void OBSStreamPrep::OpenStudio()
{
	QDesktopServices::openUrl(QUrl(IsTikTok() ? "https://livecenter.tiktok.com/producer" : "https://studio.youtube.com"));
}

void OBSStreamPrep::ScheduleToggled(bool on)
{
	whenEdit->setEnabled(on);
}

void OBSStreamPrep::accept()
{
	StoreEditor();

	for (int i = 0; i < presets.size(); ++i) {
		if (presets[i].name.isEmpty())
			presets[i].name = QTStr("StreamPrep.Preset.Default").arg(i + 1);
	}

	const QString lastId = (current >= 0 && current < presets.size()) ? presets[current].id : QString();
	if (!SaveFile(FullPath(kFileName), presets, lastId)) {
		QMessageBox::warning(this, QTStr("StreamPrep.Title"), QTStr("StreamPrep.SaveError"));
		return;
	}

	/* Hapus gambar yang sudah tidak dipakai preset mana pun. */
	QStringList inUse;
	for (const Preset &p : presets) {
		if (!p.thumbnail.isEmpty())
			inUse << p.thumbnail;
	}
	for (const QString &f : removedFiles) {
		if (!inUse.contains(f))
			QFile::remove(FullPath(f));
	}

	QDialog::accept();
}

void OBSStreamPrep::reject()
{
	/* Buang gambar yang baru disalin pada sesi ini kecuali sudah ada di berkas yang tersimpan. */
	QVector<Preset> saved;
	QString lastId;
	LoadFile(FullPath(kFileName), saved, lastId);
	QStringList savedFiles;
	for (const Preset &p : saved) {
		if (!p.thumbnail.isEmpty())
			savedFiles << p.thumbnail;
	}
	for (const QString &f : createdFiles) {
		if (!savedFiles.contains(f))
			QFile::remove(FullPath(f));
	}

	QDialog::reject();
}
