#include "export/offline_export.hpp"
#include "media/video_stream.hpp"
#include "manifest_json.hpp"
#include "trusted_key_json.hpp"

#include <QFile>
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
constexpr qint64 bundleLimit = archive::evidence_limit + 5 * 1024 * 1024;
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

void unpack(const QString& path, const QTemporaryDir& directory)
{
    TarSource source;
    source.remaining = openLocal(source.file, path, bundleLimit);
    std::unique_ptr<::archive, decltype(&archive_read_free)> input(archive_read_new(), archive_read_free);
    require(input && archive_read_support_format_tar(input.get()) == ARCHIVE_OK &&
            archive_read_support_filter_none(input.get()) == ARCHIVE_OK &&
            archive_read_open(input.get(), &source, nullptr, &TarSource::read, nullptr) == ARCHIVE_OK);
    static const QRegularExpression mediaName(R"(\A(?:clip-[1-9][0-9]*\.mp4|audio-[1-9][0-9]*\.wav)\z)");
    std::array<char, 65536> buffer{};
    QSet<QString> names;
    qint64 mediaTotal = 0;
    archive_entry* entry{};
    int result = ARCHIVE_OK;
    while ((result = archive_read_next_header(input.get(), &entry)) == ARCHIVE_OK) {
        const auto name = QString::fromUtf8(archive_entry_pathname(entry));
        const auto size = archive_entry_size(entry);
        require(names.size() < 4096 && !names.contains(name) && archive_entry_filetype(entry) == AE_IFREG &&
                !archive_entry_symlink(entry) && !archive_entry_hardlink(entry) &&
                !archive_entry_sparse_count(entry) && archive_entry_size_is_set(entry) && size > 0);
        if (name == "manifest.json") {
            require(size <= manifestLimit);
        } else if (name == "manifest.sig") {
            require(size == 2 * crypto_sign_BYTES);
        } else {
            require(name.size() <= 32 && mediaName.match(name).hasMatch() &&
                    size <= archive::evidence_limit - mediaTotal);
            mediaTotal += size;
        }
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        qint64 written = 0;
        for (auto count = archive_read_data(input.get(), buffer.data(), buffer.size()); count != 0;
             count = archive_read_data(input.get(), buffer.data(), buffer.size())) {
            require(count > 0 && count <= size - written && file.write(buffer.data(), count) == count);
            written += count;
        }
        require(written == size && file.flush());
        names.insert(name);
    }
    require(result == ARCHIVE_EOF && archive_read_close(input.get()) == ARCHIVE_OK);
}
}

struct OfflineExport::Package {
    struct Period {
        qint64 begin{}, end{}, origin{};
        QString file, codec;
    };
    QTemporaryDir directory;
    QList<Period> periods;
    QString point;
};

struct OfflineExport::Verification {
    std::shared_ptr<Package> package;
    QString error;
};

OfflineExport::Verification OfflineExport::verify(const QString& bundle, const QString& key)
{
    auto package = std::make_shared<Package>();
    try {
        require(package->directory.isValid() && sodium_init() >= 0);
        unpack(bundle, package->directory);
    } catch (const std::exception&) {
        return {{}, tr("Could not unpack the export package safely.")};
    }
    try {
        QFile keyFile;
        const auto keySize = openLocal(keyFile, key, keyLimit);
        const auto keyBytes = keyFile.read(keySize + 1);
        require(keyBytes.size() == keySize);
        const auto trusted = nlohmann::json::parse(keyBytes.begin(), keyBytes.end()).get<archive::TrustedExportKey>();
        const auto verified =
            archive::verify_evidence(QFile::encodeName(package->directory.path()).constData(), trusted);
        require(verified.fragment.has_value());
        const auto manifest = nlohmann::json::parse(verified.signed_manifest);
        package->point = QString::fromStdString(verified.fragment->point_id);
        for (const auto& row : manifest.at("periods")) {
            Package::Period period;
            period.begin = row.at("begin_utc_us").get<qint64>();
            period.end = row.at("end_utc_us").get<qint64>();
            period.origin = period.begin;
            if (row.at("state") == "recorded") {
                period.file = package->directory.filePath(QString::fromStdString(row.at("file").get<std::string>()));
                const auto transform = row.at("transform").get<std::string>();
                const bool original = transform == "original" || transform == "original_with_decode_context";
                const auto source = archive::parse_manifest(row.at("source"));
                period.codec = original ? QString::fromStdString(source.tracks.front().codec) : QStringLiteral("h264");
                if (transform == "original_with_decode_context")
                    period.origin = source.begin_us();
                require((period.codec == "h264" || period.codec == "h265") && period.origin >= 0 &&
                        period.end > period.origin && period.end - period.origin <= INT64_MAX / 1000);
            }
            require(period.begin >= 0 && period.end <= 253402300799999999LL);
            package->periods.append(std::move(period));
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
    status_ = "verifying";
    emit changed();
    pending_ = new QFutureWatcher<Verification>(this);
    connect(pending_, &QFutureWatcher<Verification>::finished, this, [this] {
        auto result = pending_->result();
        std::exchange(pending_, nullptr)->deleteLater();
        package_ = std::move(result.package);
        error_ = std::move(result.error);
        status_ = package_ ? "verified" : "failed";
        if (package_)
            showAt(package_->periods.first().begin);
        else
            emit changed();
    });
    pending_->setFuture(QtConcurrent::run(&OfflineExport::verify, bundle.toLocalFile(), key.toLocalFile()));
}

void OfflineExport::attach(QQuickItem* surface)
{
    if (surface_)
        return;
    surface_ = surface;
    if (!surface_ || !surface_->window())
        return;
    connect(surface_->window(), &QQuickWindow::frameSwapped, this, [this] {
        surfaceReady_ = true;
        if (package_)
            showAt(positionUs_);
    }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
}

void OfflineExport::stop()
{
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
    positionUs_ = 0;
    frame_ = playing_ = false;
    forceSoftware_ = false;
    emit changed();
}

QString OfflineExport::point() const { return package_ ? package_->point : QString{}; }
QString OfflineExport::codec() const { return period_ >= 0 ? package_->periods.at(period_).codec : QString{}; }
double OfflineExport::begin() const { return package_ ? double(package_->periods.first().begin) / 1000 : 0; }
double OfflineExport::end() const { return package_ ? double(package_->periods.last().end) / 1000 : 0; }
bool OfflineExport::gap() const { return period_ >= 0 && package_->periods.at(period_).file.isEmpty(); }
bool OfflineExport::nextAvailable() const { return period_ >= 0 && period_ + 1 < package_->periods.size(); }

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
    positionUs_ = std::clamp(time, package_->periods.first().begin, package_->periods.last().end - 1);
    const auto& periods = package_->periods;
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
        showAt(positionUs_ >= package_->periods.at(period_).end - 1 ? package_->periods.at(period_).begin : positionUs_);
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
        showAt(package_->periods.at(period_ + 1).begin);
}

void OfflineExport::update()
{
    if (!stream_->error().isEmpty() || (!frame_ && loading_.hasExpired(12000))) {
        playbackFailed();
        return;
    }
    const auto& span = package_->periods.at(period_);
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
