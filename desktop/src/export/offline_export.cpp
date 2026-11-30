#include "export/offline_export.hpp"
#include "export/fragment_manifest.hpp"
#include "media/video_stream.hpp"
#include "manifest_json.hpp"
#include "trusted_key_json.hpp"

#include <QFile>
#include <QDir>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtConcurrentRun>
#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <sodium.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace bacuri::vms::client
{
namespace
{
constexpr qint64 manifestLimit = 4 * 1024 * 1024;
constexpr qint64 keyLimit = 64 * 1024;

void require(bool condition)
{
    if (!condition)
        throw std::invalid_argument("Invalid export file");
}

qint64 openLocal(QFile& file, const QString& path, qint64 limit)
{
    const auto name = QFile::encodeName(path);
    const int fd = ::open(name.constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    require(fd >= 0);
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        throw std::invalid_argument("Cannot open export file");
    }
    struct stat info{};
    require(::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size <= limit);
    return info.st_size;
}

struct TarSource {
    QFile file;
    qint64 remaining{};
    std::array<char, 65536> buffer{};

    static la_ssize_t read(::archive*, void* data, const void** bytes)
    {
        auto& input = *static_cast<TarSource*>(data);
        *bytes = input.buffer.data();
        if (input.remaining == 0)
            return 0;
        const auto count = input.file.read(input.buffer.data(), std::min(input.remaining, qint64(input.buffer.size())));
        if (count <= 0)
            return -1;
        input.remaining -= count;
        return count;
    }
};

void unpack(const QString& path, const QTemporaryDir& directory, std::stop_token stop)
{
    TarSource source;
    source.remaining = openLocal(source.file, path, caseTarLimit);
    std::unique_ptr<::archive, decltype(&archive_read_free)> input(archive_read_new(), archive_read_free);
    require(input && archive_read_support_format_tar(input.get()) == ARCHIVE_OK &&
            archive_read_support_filter_none(input.get()) == ARCHIVE_OK &&
            archive_read_open(input.get(), &source, nullptr, &TarSource::read, nullptr) == ARCHIVE_OK);
    static const QRegularExpression mediaName(R"(\A(?:clip-[1-9][0-9]*\.mp4|audio-[1-9][0-9]*\.wav)\z)");
    static const QRegularExpression materialName(R"(\Amaterial-(?:[1-9]|[12][0-9]|3[0-2])\z)");
    std::array<char, 65536> buffer{};
    QSet<QString> names;
    qint64 mediaTotal = 0, total = 0;
    archive_entry* entry{};
    int result = ARCHIVE_OK;
    while ((result = archive_read_next_header(input.get(), &entry)) == ARCHIVE_OK) {
        require(!stop.stop_requested());
        auto name = QString::fromUtf8(archive_entry_pathname(entry));
        const auto size = archive_entry_size(entry);
        const bool isDirectory = archive_entry_filetype(entry) == AE_IFDIR;
        if (isDirectory && name.endsWith('/'))
            name.chop(1);
        require(names.size() < 32768 && !names.contains(name) && !archive_entry_symlink(entry) &&
                !archive_entry_hardlink(entry) && !archive_entry_sparse_count(entry));
        names.insert(name);
        if (isDirectory) {
            require(size == 0 && materialName.match(name).hasMatch() && QDir(directory.path()).mkpath(name));
            continue;
        }
        require(archive_entry_filetype(entry) == AE_IFREG && archive_entry_size_is_set(entry) && size > 0 &&
                size <= archive::evidence_limit + manifestLimit - total);
        total += size;
        const auto slash = name.indexOf('/');
        if (slash >= 0) {
            const auto parent = name.left(slash);
            require(materialName.match(parent).hasMatch() && QDir(directory.path()).mkpath(parent));
        }
        const auto member = name.mid(slash + 1);
        if (member == "manifest.json") {
            require(size <= manifestLimit);
        } else if (member == "manifest.sig") {
            require(size == 2 * crypto_sign_BYTES);
        } else {
            require(member.size() <= 32 && mediaName.match(member).hasMatch() &&
                    size <= archive::evidence_limit - mediaTotal);
            mediaTotal += size;
        }
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        qint64 written = 0;
        for (auto count = archive_read_data(input.get(), buffer.data(), buffer.size()); count != 0;
             count = archive_read_data(input.get(), buffer.data(), buffer.size())) {
            require(!stop.stop_requested() && count > 0 && count <= size - written && file.write(buffer.data(), count) == count);
            written += count;
        }
        require(written == size && file.flush());
    }
    require(result == ARCHIVE_EOF && archive_read_close(input.get()) == ARCHIVE_OK);
}
}

struct OfflineExport::Package {
    struct Period {
        qint64 begin{}, end{}, origin{};
        QString file, codec;
        QString audio;
        qint64 audioBegin{}, audioEnd{};
        QVariantMap presentation;
    };
    struct Material {
        QString point;
        QList<Period> periods;
    };
    QTemporaryDir directory;
    QString number;
    QList<Material> materials;
};

struct OfflineExport::Verification {
    std::shared_ptr<Package> package;
    QString error;
};

OfflineExport::Verification OfflineExport::verify(const QString& bundle, const QString& key, std::stop_token stop)
{
    auto package = std::make_shared<Package>();
    try {
        require(package->directory.isValid() && sodium_init() >= 0);
        unpack(bundle, package->directory, stop);
    } catch (const std::exception&) {
        return {{}, tr("Could not unpack the export package safely.")};
    }
    try {
        QFile keyFile;
        const auto keySize = openLocal(keyFile, key, keyLimit);
        const auto keyBytes = keyFile.read(keySize + 1);
        require(keyBytes.size() == keySize);
        const auto trusted =
            nlohmann::json::parse(keyBytes.begin(), keyBytes.end()).get<archive::TrustedExportKey>();
        const auto verified =
            archive::verify_evidence(QFile::encodeName(package->directory.path()).constData(), trusted, stop);
        const auto manifest = nlohmann::json::parse(verified.signed_manifest);
        const auto addMaterial = [&](const nlohmann::json& description, const QString& folder) {
            Package::Material material;
            material.point = QString::fromStdString(description.at("point_id").get<std::string>());
            for (const auto& row : description.at("periods")) {
                require(!stop.stop_requested());
                Package::Period period;
                period.begin = row.at("begin_utc_us").get<qint64>();
                period.end = row.at("end_utc_us").get<qint64>();
                period.origin = period.begin;
                if (row.at("state") == "recorded") {
                    period.file = QDir(folder).filePath(QString::fromStdString(row.at("file").get<std::string>()));
                    const auto transform = row.at("transform").get<std::string>();
                    const bool original = transform == "original" || transform == "original_with_decode_context";
                    const auto source = archive::parse_manifest(row.at("source"));
                    static const auto string = [](const auto& value) {
                        return QString::fromStdString(value.template get<std::string>());
                    };
                    const auto& raw = row.at("source");
                    period.presentation = {{"device", string(raw.at("device_id"))},
                                           {"channel", string(raw.at("channel_id"))},
                                           {"node", string(raw.at("recording_node_id"))},
                                           {"maskCount", row.contains("masks") ? int(row.at("masks").size()) : 0}};
                    if (row.contains("audio") && !row.at("audio").is_null()) {
                        const auto& sound = row.at("audio");
                        period.audio = QDir(folder).filePath(string(sound.at("file")));
                        period.audioBegin = sound.at("begin_utc_us").get<qint64>();
                        period.audioEnd = sound.at("end_utc_us").get<qint64>();
                        period.presentation["audio"] = true;
                        period.presentation["audioBegin"] = double(period.audioBegin) / 1000;
                        period.presentation["audioEnd"] = double(period.audioEnd) / 1000;
                    }
                    period.codec =
                        original ? QString::fromStdString(source.tracks.front().codec) : QStringLiteral("h264");
                    if (transform == "original_with_decode_context")
                        period.origin = source.begin_us();
                    require((period.codec == "h264" || period.codec == "h265") && period.origin >= 0 &&
                            period.end > period.origin && period.end - period.origin <= INT64_MAX / 1000);
                }
                require(period.begin >= 0 && period.end <= 253402300799999999LL);
                material.periods.append(std::move(period));
            }
            package->materials.append(std::move(material));
        };
        if (verified.fragment) {
            addMaterial(manifest, package->directory.path());
        } else {
            package->number = QString::fromStdString(manifest.at("case").at("number").get<std::string>());
            for (const auto& part : manifest.at("parts")) {
                const auto folder =
                    package->directory.filePath(QString::fromStdString(part.at("directory").get<std::string>()));
                QFile child(QDir(folder).filePath("manifest.json"));
                require(child.open(QIODevice::ReadOnly));
                const auto bytes = child.readAll();
                addMaterial(nlohmann::json::parse(bytes.begin(), bytes.end()), folder);
            }
        }
        return {std::move(package), {}};
    } catch (const std::exception&) {
        return {{}, tr("Export verification failed. Check the package and the trusted site key.")};
    }
}

OfflineExport::OfflineExport(QObject* parent) : QObject(parent)
{
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &OfflineExport::update);
}

OfflineExport::~OfflineExport()
{
    verificationStop_.request_stop();
    stream_.reset();
}

void OfflineExport::open(const QUrl& bundle, const QUrl& key)
{
    if (pending_)
        return;
    stop();
    if (!bundle.isLocalFile() || !key.isLocalFile()) {
        status_ = "failed";
        error_ = tr("Choose a local package and trusted site key.");
        emit changed();
        return;
    }
    verificationStop_ = std::stop_source{};
    status_ = "verifying";
    pending_ = new QFutureWatcher<Verification>(this);
    connect(pending_, &QFutureWatcher<Verification>::finished, this, [this] {
        auto result = pending_->result();
        std::exchange(pending_, nullptr)->deleteLater();
        package_ = std::move(result.package);
        error_ = std::move(result.error);
        status_ = package_ ? "verified" : "failed";
        if (package_)
            showAt(package_->materials.first().periods.first().begin);
        else
            emit changed();
    });
    pending_->setFuture(QtConcurrent::run(&OfflineExport::verify, bundle.toLocalFile(), key.toLocalFile(),
                                          verificationStop_.get_token()));
    emit changed();
}

void OfflineExport::attach(QQuickItem* surface)
{
    if (surface == surface_)
        return;
    if (surface_)
        disconnect(surface_, nullptr, this, nullptr);
    surface_ = surface;
    if (surface) {
        connect(surface, &QQuickItem::windowChanged, this, &OfflineExport::bindWindow);
        connect(surface, &QObject::destroyed, this, [this] { bindWindow(nullptr); });
    }
    bindWindow(surface ? surface->window() : nullptr);
}

void OfflineExport::bindWindow(QQuickWindow* window)
{
    disconnect(firstFrame_);
    timer_.stop();
    stream_.reset();
    surfaceReady_ = frame_ = false;
    if (!window) {
        playing_ = false;
        emit changed();
        return;
    }
    firstFrame_ = connect(window, &QQuickWindow::frameSwapped, this, [this, window] {
        if (!surface_ || surface_->window() != window)
            return;
        surfaceReady_ = true;
        if (package_)
            showAt(positionUs_);
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    window->update();
}

void OfflineExport::stop()
{
    verificationStop_.request_stop();
    if (pending_) {
        pending_->disconnect(this);
        std::exchange(pending_, nullptr)->deleteLater();
    }
    timer_.stop();
    stream_.reset();
    package_.reset();
    status_.clear();
    error_.clear();
    period_ = -1;
    material_ = 0;
    positionUs_ = 0;
    frame_ = playing_ = false;
    forceSoftware_ = false;
    sound_ = false;
    emit changed();
}

QString OfflineExport::point() const
{
    return package_ ? package_->materials.at(material_).point : QString{};
}
QString OfflineExport::codec() const
{
    return period_ >= 0 ? package_->materials.at(material_).periods.at(period_).codec : QString{};
}
double OfflineExport::begin() const
{
    return package_ ? double(package_->materials.at(material_).periods.first().begin) / 1000 : 0;
}
double OfflineExport::end() const
{
    return package_ ? double(package_->materials.at(material_).periods.last().end) / 1000 : 0;
}
bool OfflineExport::gap() const
{
    return period_ >= 0 && package_->materials.at(material_).periods.at(period_).file.isEmpty();
}
bool OfflineExport::nextAvailable() const
{
    return period_ >= 0 && period_ + 1 < package_->materials.at(material_).periods.size();
}

QString OfflineExport::caseNumber() const
{
    return package_ ? package_->number : QString{};
}

QVariantList OfflineExport::materials() const
{
    QVariantList result;
    if (package_)
        for (const auto& row : package_->materials)
            result.append(QVariantMap{{"point", row.point},
                                      {"start", double(row.periods.first().begin) / 1000},
                                      {"end", double(row.periods.last().end) / 1000}});
    return result;
}

QVariantMap OfflineExport::presentation() const
{
    return period_ >= 0 ? package_->materials.at(material_).periods.at(period_).presentation : QVariantMap{};
}

void OfflineExport::selectMaterial(int index)
{
    if (!package_ || index < 0 || index >= package_->materials.size() || index == material_)
        return;
    material_ = index;
    playing_ = false;
    showAt(package_->materials.at(material_).periods.first().begin);
}

void OfflineExport::setSound(bool enabled)
{
    if (!package_ || sound_ == enabled)
        return;
    sound_ = enabled;
    showAt(positionUs_);
}

void OfflineExport::seek(double utcMs)
{
    if (package_ && std::isfinite(utcMs))
        showAt(qint64(std::clamp(utcMs, begin(), end()) * 1000));
}

void OfflineExport::showAt(qint64 time)
{
    timer_.stop();
    stream_.reset();
    error_.clear();
    frame_ = false;
    const auto& periods = package_->materials.at(material_).periods;
    positionUs_ = std::clamp(time, periods.first().begin, periods.last().end - 1);
    const auto selected = std::ranges::find_if(periods, [this](const auto& span) {
        return positionUs_ < span.end;
    });
    period_ = selected - periods.cbegin();
    if (selected->file.isEmpty()) {
        playing_ = false;
    } else if (surfaceReady_ && surface_ && surface_->window()) {
        StreamOptions options{.source = selected->file,
                              .codec = selected->codec,
                              .decoder = forceSoftware_ ? DecoderChoice::software : DecoderChoice::automatic,
                              .transport = StreamSource::archive_file,
                              .archiveOffsetUs = positionUs_ - selected->origin,
                              .archiveBeginUs = selected->begin - selected->origin,
                              .archiveEndUs = selected->end - selected->origin};
        if (sound_ && !selected->audio.isEmpty() && positionUs_ < selected->audioEnd) {
            constexpr qint64 sampleUs = 125, wavHeader = 44;
            const auto skipped =
                (std::max<qint64>(0, positionUs_ - selected->audioBegin) + sampleUs - 1) / sampleUs;
            const auto actual = selected->audioBegin + skipped * sampleUs;
            QFile audio(selected->audio);
            if (actual < selected->audioEnd && audio.open(QIODevice::ReadOnly) &&
                audio.seek(wavHeader + 2 * skipped)) {
                options.archivePcm = audio.read(2 * ((selected->audioEnd - actual) / sampleUs));
                options.archivePcmStartUs = actual - positionUs_;
            }
        }
        stream_ = std::make_unique<VideoStream>(0, options);
        stream_->attach(surface_, surface_->window());
        stream_->create();
        if (!stream_->setPaused(!playing_)) {
            playbackFailed();
            return;
        }
        loading_.restart();
        timer_.start();
    }
    emit changed();
}

void OfflineExport::toggle()
{
    if (!package_)
        return;
    if (gap()) {
        playing_ = nextAvailable();
        next();
    } else if (!stream_ || stream_->ended()) {
        playing_ = true;
        const auto& span = package_->materials.at(material_).periods.at(period_);
        showAt(positionUs_ >= span.end - 1 ? span.begin : positionUs_);
    } else {
        playing_ = !playing_;
        if (!stream_->setPaused(!playing_))
            playbackFailed();
        else
            emit changed();
    }
}

void OfflineExport::next()
{
    if (nextAvailable())
        showAt(package_->materials.at(material_).periods.at(period_ + 1).begin);
}

void OfflineExport::update()
{
    if (!stream_->error().isEmpty() || (!frame_ && loading_.hasExpired(12000))) {
        playbackFailed();
        return;
    }
    const auto& span = package_->materials.at(material_).periods.at(period_);
    if (const auto pts = stream_->elapsedFrameUs()) {
        positionUs_ = std::clamp(span.origin + *pts, span.begin, span.end - 1);
        frame_ = true;
    }
    if (stream_->ended() && playing_) {
        if (!frame_) {
            playbackFailed();
            return;
        }
        if (nextAvailable()) {
            next();
            return;
        }
        timer_.stop();
        playing_ = false;
        positionUs_ = span.end - 1;
    }
    emit changed();
}

void OfflineExport::playbackFailed()
{
    if (stream_ && stream_->hardwareActive() && !forceSoftware_) {
        forceSoftware_ = true;
        showAt(positionUs_);
        return;
    }
    timer_.stop();
    stream_.reset();
    frame_ = playing_ = false;
    error_ = tr("Could not play the verified video.");
    emit changed();
}
}
