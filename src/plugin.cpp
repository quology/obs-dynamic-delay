// SPDX-License-Identifier: GPL-2.0-or-later
#include <winsock2.h>
#include <windows.h>

#include "output.hpp"
#include "delay_queue.hpp"
#include <mbedtls/threading.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-dynamic-delay", "en-US")

MODULE_EXPORT const char *obs_module_description()
{
    return "Native on-demand RAM stream delay for OBS Studio";
}

namespace {
using namespace delay;
using OutputRef = std::unique_ptr<obs_output_t, decltype(&obs_output_release)>;
using ServiceRef = std::unique_ptr<obs_service_t, decltype(&obs_service_release)>;
constexpr char dockId[] = "obs-dynamic-delay";
constexpr char settingsFile[] = "settings.json";
constexpr double mebibyte = 1024.0 * 1024;
constexpr std::array delayPresets{15, 30, 60, 120, 180};
constexpr int minimumDelaySeconds = 1;
constexpr int maximumDelaySeconds = 300;
constexpr int dockSpacing = 6;
constexpr int buttonHeight = 26;
constexpr std::array hotkeyNames{"dynamic_delay.enable", "dynamic_delay.live", "dynamic_delay.toggle",
                                "dynamic_delay.start_stream"};
constexpr std::array hotkeyLabels{"Dynamic Delay: Enable delay", "Dynamic Delay: Return to live",
                                 "Dynamic Delay: Toggle delay", "Dynamic Delay: Start streaming"};

#if defined(MBEDTLS_THREADING_ALT)
void tlsInit(mbedtls_threading_mutex_t *mutex)
{
    auto *section = static_cast<CRITICAL_SECTION *>(bzalloc(sizeof(CRITICAL_SECTION)));
    InitializeCriticalSection(section);
    *mutex = section;
}

void tlsFree(mbedtls_threading_mutex_t *mutex)
{
    auto *section = static_cast<CRITICAL_SECTION *>(*mutex);
    if (!section)
        return;
    DeleteCriticalSection(section);
    bfree(section);
    *mutex = nullptr;
}

int tlsLock(mbedtls_threading_mutex_t *mutex)
{
    if (!*mutex)
        return MBEDTLS_ERR_THREADING_BAD_INPUT_DATA;
    EnterCriticalSection(static_cast<CRITICAL_SECTION *>(*mutex));
    return 0;
}

int tlsUnlock(mbedtls_threading_mutex_t *mutex)
{
    if (!*mutex)
        return MBEDTLS_ERR_THREADING_BAD_INPUT_DATA;
    LeaveCriticalSection(static_cast<CRITICAL_SECTION *>(*mutex));
    return 0;
}
#endif

OutputRef currentOutput()
{
    return OutputRef(obs_frontend_get_streaming_output(), obs_output_release);
}

class Dock final : public QWidget {
public:
    Dock()
    {
        setMinimumWidth(300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        setStyleSheet(QStringLiteral(
            "QLabel, QCheckBox, QSpinBox, QPushButton { font-size: 12px; } "
            "QPushButton[compactDelayButton=\"true\"], QPushButton#delayOptionsButton, QSpinBox#delayTarget { "
            "min-height: 24px; max-height: 24px; margin: 0; "
            "padding-top: 0; padding-bottom: 0; border-radius: 2px; } "
            "QPushButton[compactDelayButton=\"true\"] { padding: 0 6px; } "
            "QCheckBox#delayViewerCountdown { margin: 0; } "
            "QLabel#delayEffectiveValue { font-size: 24px; font-weight: 600; } "
            "QFrame#delaySeparator { background-color: palette(mid); border: none; }"));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(10, 10, 10, 10);
        layout->setSpacing(dockSpacing);

        auto *summary = new QHBoxLayout;
        summary->setSpacing(dockSpacing);
        statusDot_->setFixedSize(6, 6);
        state_->setObjectName(QStringLiteral("delayState"));
        summary->addWidget(statusDot_, 0, Qt::AlignVCenter);
        summary->addWidget(state_, 0, Qt::AlignVCenter);
        summary->addStretch();

        auto *readout = new QVBoxLayout;
        readout->setSpacing(0);
        effective_->setObjectName(QStringLiteral("delayEffectiveValue"));
        effective_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        effectiveCaption_->setObjectName(QStringLiteral("delayEffectiveCaption"));
        effectiveCaption_->setProperty("class", QStringLiteral("text-muted"));
        effectiveCaption_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        readout->addWidget(effective_);
        readout->addWidget(effectiveCaption_);
        summary->addLayout(readout);
        auto *summarySection = new QVBoxLayout;
        summarySection->setSpacing(0);
        summarySection->addLayout(summary);
        summarySection->addWidget(separator());
        layout->addLayout(summarySection);

        auto *target = new QHBoxLayout;
        target->setSpacing(dockSpacing);
        auto *targetLabel = new QLabel(tr("Target delay"));
        targetLabel->setBuddy(seconds_);
        seconds_->setObjectName(QStringLiteral("delayTarget"));
        seconds_->setRange(minimumDelaySeconds, maximumDelaySeconds);
        seconds_->setSuffix(tr(" s"));
        seconds_->setFixedWidth(76);
        target->addWidget(targetLabel, 1);
        target->addWidget(seconds_);
        layout->addLayout(target);

        slider_->setObjectName(QStringLiteral("delaySlider"));
        slider_->setAccessibleName(tr("Target delay slider"));
        slider_->setAccessibleDescription(tr("Target delay in seconds"));
        slider_->setRange(minimumDelaySeconds, maximumDelaySeconds);
        slider_->setSingleStep(1);
        slider_->setPageStep(1);
        slider_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        layout->addWidget(slider_);

        auto *presets = new QHBoxLayout;
        presets->setSpacing(dockSpacing);
        for (std::size_t i = 0; i < delayPresets.size(); ++i) {
            const int seconds = delayPresets[i];
            auto *preset = new QPushButton(tr("%1s").arg(seconds), this);
            presetButtons_[i] = preset;
            preset->setObjectName(QStringLiteral("delayPreset%1").arg(seconds));
            preset->setCheckable(true);
            preset->setAccessibleName(tr("Set delay to %1 seconds").arg(seconds));
            preset->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            preset->setProperty("compactDelayButton", true);
            preset->setFixedHeight(buttonHeight);
            presets->addWidget(preset, 1);
            connect(preset, &QPushButton::clicked, this, [this, seconds] {
                seconds_->setValue(seconds);
                syncPresets();
            });
        }
        layout->addLayout(presets);
        countdown_->setObjectName(QStringLiteral("delayViewerCountdown"));
        countdown_->setToolTip(tr("Shows the countdown on the holding screen. Turn off Keep Gameplay Live While "
                                  "Buffering in Options to use it."));
        auto *optionsButton = new QPushButton(tr("Options"), this);
        optionsButton->setObjectName(QStringLiteral("delayOptionsButton"));
        optionsButton->setAccessibleName(tr("Dynamic Delay options"));
        optionsButton->setFixedHeight(buttonHeight);
        auto *optionsRow = new QHBoxLayout;
        optionsRow->setSpacing(dockSpacing);
        optionsRow->addWidget(countdown_, 0, Qt::AlignVCenter);
        optionsRow->addStretch();
        optionsRow->addWidget(optionsButton);
        layout->addLayout(optionsRow);

        ramWarning_->setObjectName(QStringLiteral("delayRamWarning"));
        ramWarning_->setWordWrap(true);
        ramWarning_->setToolTip(tr("The suggested delay targets 70% of the RAM limit at the current estimated rate."));
        ramWarning_->hide();
        layout->addWidget(ramWarning_);

        action_->setObjectName(QStringLiteral("delayAction"));
        action_->setProperty("compactDelayButton", true);
        action_->setProperty("class", QStringLiteral("button-primary"));
        action_->setFixedHeight(buttonHeight);
        layout->addWidget(action_);
        layout->addStretch();

        load();
        setupOptions(optionsButton);
        slider_->setValue(seconds_->value());
        syncPresets();

        connect(action_, &QPushButton::clicked, this, [this] {
            auto output = currentOutput();
            Status status;
            if (!outputStatus(output.get(), status))
                return;
            switch (status.state) {
            case State::Live:
                if (status.connected)
                    enable();
                break;
            case State::Buffering:
            case State::Delayed:
                live();
                break;
            case State::Returning:
            case State::Fault:
                break;
            }
        });
        auto *saveTarget = new QTimer(this);
        saveTarget->setSingleShot(true);
        saveTarget->setInterval(150);
        connect(saveTarget, &QTimer::timeout, this, [this] { save(); });
        connect(slider_, &QSlider::valueChanged, seconds_, &QSpinBox::setValue);
        connect(seconds_, &QSpinBox::valueChanged, this, [this, saveTarget](int value) {
            const QSignalBlocker blocker(slider_);
            slider_->setValue(value);
            syncPresets();
            saveTarget->start();
            refresh();
        });
        connect(countdown_, &QCheckBox::toggled, this, [this] { save(); });
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start(200);
        refresh();
    }

    ~Dock() override
    {
        if (hotkeysRegistered_)
            shutdown();
    }

    void shutdown()
    {
        save();
        for (auto id : hotkeys_) {
            if (id != OBS_INVALID_HOTKEY_ID)
                obs_hotkey_unregister(id);
        }
        hotkeysRegistered_ = false;
    }

    void refresh()
    {
        auto output = currentOutput();
        Status status;
        bool ownsOutput = outputStatus(output.get(), status);
        bool reconnecting = ownsOutput && obs_output_reconnecting(output.get());
        bool streaming = obs_frontend_streaming_active();
        if (streaming || reconnecting)
            startIssued_ = false;
        QString label;
        auto caption = tr("Effective delay");
        auto readout = tr("%1 s").arg(status.effectiveSeconds, 0, 'f', 1);
        QString actionText = tr("Enable %1s Delay").arg(seconds_->value());
        const char *color = "#898D95";
        bool actionEnabled = false;
        const bool targetsEnabled = status.state == State::Live || status.state == State::Fault;
        const bool canReturn = status.connected || reconnecting;

        switch (status.state) {
        case State::Live:
            label = status.connected ? tr("Live") : tr("Idle");
            color = status.connected ? "#64AD7D" : color;
            actionEnabled = status.connected;
            break;
        case State::Buffering:
            label = reconnecting && !status.connected ? tr("Reconnecting") : tr("Buffering");
            if (status.sendingLiveDuringFill)
                label = tr("Still live");
            else if (status.sendingHoldingScreen)
                label = tr("Holding screen");
            if (!status.connected || status.waitingForKeyframe) {
                caption = status.connected ? tr("Waiting for keyframe") : tr("Waiting for connection");
                readout = QStringLiteral("—");
            } else {
                caption = status.sendingLiveDuringFill ? tr("Replay starts in") : tr("Gameplay starts in");
                readout = tr("%1 s").arg(status.secondsRemaining);
            }
            color = "#AD771F";
            actionText = tr("Cancel Buffering");
            actionEnabled = canReturn;
            break;
        case State::Delayed:
            label = tr("Delayed");
            caption = tr("Behind live");
            color = "#9064CE";
            actionText = tr("Return to Live");
            actionEnabled = canReturn;
            break;
        case State::Returning:
            label = tr("Returning");
            caption = status.connected ? tr("Waiting for keyframe") : tr("Waiting for connection");
            readout = QStringLiteral("—");
            color = "#AD771F";
            actionText = tr("Return to Live");
            break;
        case State::Fault:
            label = tr("Error");
            color = "#CE4E53";
            break;
        }

        if (!uiError_.isEmpty() || (status.state == State::Live && !status.error.isEmpty())) {
            label = tr("Error");
            color = "#CE4E53";
        }

        state_->setText(label);
        if (dotColor_ != QLatin1String(color)) {
            dotColor_ = QLatin1String(color);
            statusDot_->setStyleSheet(QStringLiteral("background-color: %1; border: none; border-radius: 3px;").arg(dotColor_));
        }

        effectiveCaption_->setText(caption);
        effective_->setText(readout);
        effective_->setAccessibleName(tr("%1, %2").arg(caption, readout));

        seconds_->setEnabled(targetsEnabled);
        slider_->setEnabled(targetsEnabled);
        countdown_->setEnabled(targetsEnabled && !liveWhileBuffering_);
        liveBufferingAction_->setEnabled(targetsEnabled);
        for (auto *preset : presetButtons_)
            preset->setEnabled(targetsEnabled);
        action_->setText(actionText);
        action_->setEnabled(actionEnabled);
        QString warning;
        if (status.connected && status.state == State::Live) {
            const auto estimate = estimateBuffer(status.bufferBytesPerSecond, seconds_->value(), capacityBytes_);
            if (estimate.warn) {
                warning = tr("RAM warning · %1/%2 MiB estimated")
                    .arg(estimate.bytes / mebibyte, 0, 'f', 0)
                    .arg(static_cast<double>(capacityBytes_) / mebibyte, 0, 'f', 0);
                warning += QLatin1Char('\n');
                warning += estimate.suggestedSeconds >= minimumDelaySeconds
                    ? tr("Suggested delay · %1 s or less").arg(estimate.suggestedSeconds)
                    : tr("Lower the bitrate to leave room in the buffer.");
            }
        }
        if (ramWarning_->text() != warning) {
            ramWarning_->setText(warning);
            ramWarning_->setVisible(!warning.isEmpty());
            action_->setAccessibleDescription(warning);
        }
        startAction_->setEnabled(!streaming && !reconnecting && !startIssued_);

        if (diagnostics_ && diagnostics_->isVisible()) {
            diagnosticConnection_->setText(reconnecting ? tr("Reconnecting") : status.connected ? tr("Connected") :
                streaming ? tr("Standard OBS stream") : startIssued_ ? tr("Connecting") : tr("Disconnected"));
            const auto limit = status.capacity ? status.capacity : capacityBytes_;
            diagnosticMemory_->setText(tr("%1 / %2 MiB (%3%)").arg(static_cast<double>(status.bytes) / mebibyte, 0, 'f', 1)
                                      .arg(static_cast<double>(limit) / mebibyte, 0, 'f', 0)
                                      .arg(static_cast<double>(status.bytes) * 100.0 / static_cast<double>(limit), 0, 'f', 0));
            auto message = status.error.isEmpty() ? uiError_ : status.error;
            if (message.isEmpty() && streaming && !ownsOutput)
                message = tr("Use Options → Start Streaming with Dynamic Delay for the next session.");
            if (message.isEmpty() && status.waitingForKeyframe)
                message = tr("Waiting for a keyframe.");
            diagnosticDetail_->setText(message.isEmpty() ? tr("No issues reported.") : message);
        }
    }

    void streamEvent(enum obs_frontend_event event)
    {
        if (event == OBS_FRONTEND_EVENT_STREAMING_STARTED || event == OBS_FRONTEND_EVENT_STREAMING_STOPPED)
            startIssued_ = false;
        refresh();
    }

private:
    void setupOptions(QPushButton *button)
    {
        auto *menu = new QMenu(button);
        menu->setObjectName(QStringLiteral("delayOptionsMenu"));
        startAction_ = menu->addAction(tr("Start Streaming with Dynamic Delay"), this, [this] { startStream(); });
        startAction_->setObjectName(QStringLiteral("delayOptionStart"));
        menu->addSeparator();
        liveBufferingAction_ = menu->addAction(tr("Keep Gameplay Live While Buffering"));
        liveBufferingAction_->setObjectName(QStringLiteral("delayOptionLiveBuffering"));
        liveBufferingAction_->setCheckable(true);
        liveBufferingAction_->setChecked(liveWhileBuffering_);
        connect(liveBufferingAction_, &QAction::toggled, this, [this](bool checked) {
            liveWhileBuffering_ = checked;
            save();
            refresh();
        });
        auto *diagnostics = menu->addAction(tr("Dynamic Delay Diagnostics"), this, [this] { showDiagnostics(); });
        diagnostics->setObjectName(QStringLiteral("delayOptionDiagnostics"));
        button->setMenu(menu);
    }

    void syncPresets()
    {
        for (std::size_t i = 0; i < delayPresets.size(); ++i)
            presetButtons_[i]->setChecked(seconds_->value() == delayPresets[i]);
    }

    static QFrame *separator()
    {
        auto *line = new QFrame;
        line->setObjectName(QStringLiteral("delaySeparator"));
        line->setFixedHeight(1);
        return line;
    }

    void showDiagnostics()
    {
        if (!diagnostics_) {
            diagnostics_ = new QDialog(this);
            diagnostics_->setWindowTitle(tr("Dynamic Delay Diagnostics"));
            diagnostics_->setMinimumWidth(320);
            auto *layout = new QVBoxLayout(diagnostics_);
            auto *fields = new QFormLayout;
            diagnosticConnection_ = new QLabel(diagnostics_);
            diagnosticMemory_ = new QLabel(diagnostics_);
            fields->addRow(tr("Connection"), diagnosticConnection_);
            fields->addRow(tr("Buffer RAM"), diagnosticMemory_);
            layout->addLayout(fields);
            diagnosticDetail_ = new QLabel(diagnostics_);
            diagnosticDetail_->setWordWrap(true);
            layout->addWidget(diagnosticDetail_);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, diagnostics_);
            connect(buttons, &QDialogButtonBox::rejected, diagnostics_, &QDialog::close);
            layout->addWidget(buttons);
        }
        diagnostics_->show();
        diagnostics_->raise();
        diagnostics_->activateWindow();
        refresh();
    }

    static void hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *, bool pressed)
    {
        if (!pressed)
            return;
        auto *dock = static_cast<Dock *>(data);
        QMetaObject::invokeMethod(dock, [dock, id] {
            if (id == dock->hotkeys_[0])
                dock->enable();
            else if (id == dock->hotkeys_[1])
                dock->live();
            else if (id == dock->hotkeys_[2]) {
                auto output = currentOutput();
                Status status;
                if (outputStatus(output.get(), status) && status.state == State::Live)
                    dock->enable();
                else
                    dock->live();
            } else if (id == dock->hotkeys_[3]) {
                dock->startStream();
            }
        }, Qt::QueuedConnection);
    }

    void load()
    {
        char *path = obs_module_config_path(settingsFile);
        auto *data = obs_data_create_from_json_file_safe(path, "bak");
        bfree(path);
        if (!data)
            data = obs_data_create();
        obs_data_set_default_int(data, "seconds", 30);
        obs_data_set_default_int(data, "capacityMiB", capacityBytes_ >> 20);
        obs_data_set_default_bool(data, "liveWhileBuffering", true);
        seconds_->setValue(static_cast<int>(std::clamp<long long>(obs_data_get_int(data, "seconds"),
                                                                  minimumDelaySeconds, maximumDelaySeconds)));
        auto capacityMiB = std::clamp(obs_data_get_int(data, "capacityMiB"), 64LL, 4096LL);
        capacityBytes_ = static_cast<std::size_t>(capacityMiB) << 20;
        holdingScreen_ = static_cast<Screen>(std::clamp(obs_data_get_int(data, "screen"), 0LL, 2LL));
        mediaPath_ = QString::fromUtf8(obs_data_get_string(data, "path"));
        liveWhileBuffering_ = obs_data_get_bool(data, "liveWhileBuffering");
        countdown_->setChecked(obs_data_get_bool(data, "countdown"));
        extraAudioMixes_ = obs_data_get_int(data, "extraAudioMixes") & ((1LL << MAX_OUTPUT_AUDIO_ENCODERS) - 1);
        for (std::size_t i = 0; i < hotkeys_.size(); ++i) {
            hotkeys_[i] = obs_hotkey_register_frontend(hotkeyNames[i], hotkeyLabels[i], hotkey, this);
            auto *bindings = obs_data_get_array(data, hotkeyNames[i]);
            obs_hotkey_load(hotkeys_[i], bindings);
            obs_data_array_release(bindings);
        }
        obs_data_release(data);
        hotkeysRegistered_ = true;
    }

    void save()
    {
        if (!hotkeysRegistered_)
            return;
        auto *data = obs_data_create();
        obs_data_set_int(data, "seconds", seconds_->value());
        obs_data_set_int(data, "capacityMiB", capacityBytes_ >> 20);
        obs_data_set_int(data, "screen", static_cast<int>(holdingScreen_));
        obs_data_set_string(data, "path", mediaPath_.toUtf8().constData());
        obs_data_set_bool(data, "liveWhileBuffering", liveWhileBuffering_);
        obs_data_set_bool(data, "countdown", countdown_->isChecked());
        obs_data_set_int(data, "extraAudioMixes", extraAudioMixes_);
        for (std::size_t i = 0; i < hotkeys_.size(); ++i) {
            auto *bindings = obs_hotkey_save(hotkeys_[i]);
            obs_data_set_array(data, hotkeyNames[i], bindings);
            obs_data_array_release(bindings);
        }
        char *path = obs_module_config_path(settingsFile);
        if (!obs_data_save_json_safe(data, path, "tmp", "bak"))
            blog(LOG_WARNING, "[Dynamic Delay] Could not save dock settings.");
        bfree(path);
        obs_data_release(data);
    }

    void enable()
    {
        auto output = currentOutput();
        Options options{seconds_->value(), capacityBytes_, holdingScreen_, mediaPath_.trimmed(),
                        !liveWhileBuffering_ && countdown_->isChecked(), liveWhileBuffering_};
        if (enableDelay(output.get(), options))
            uiError_.clear();
        refresh();
    }

    void live()
    {
        auto output = currentOutput();
        if (returnToLive(output.get()))
            uiError_.clear();
        refresh();
    }

    void startStream()
    {
        if (obs_frontend_streaming_active() || startIssued_)
            return;
        auto *profile = obs_frontend_get_profile_config();
        if (config_get_bool(profile, "Output", "DelayEnable")) {
            uiError_ = tr("Turn off OBS Stream Delay in Settings → Advanced first.");
            refresh();
            return;
        }
        if (config_get_bool(profile, "Stream1", "EnableMultitrackVideo")) {
            uiError_ = tr("Turn off Enhanced Broadcasting in Settings → Stream first.");
            refresh();
            return;
        }
        ServiceRef original(obs_service_get_ref(obs_frontend_get_streaming_service()), obs_service_release);
        const char *protocol = original ? obs_service_get_protocol(original.get()) : nullptr;
        if (!protocol || (std::strcmp(protocol, "RTMP") != 0 && std::strcmp(protocol, "RTMPS") != 0)) {
            uiError_ = tr("Select an RTMP or RTMPS streaming service in OBS Settings.");
            refresh();
            return;
        }
        route_.reset();
        route_.reset(createRoute(original.get()));
        if (!route_) {
            uiError_ = tr("Could not select the Dynamic Delay output.");
            refresh();
            return;
        }
        uiError_.clear();
        startIssued_ = true;
        std::array<int, MAX_OUTPUT_AUDIO_ENCODERS> mixBitrates{};
        for (std::size_t i = 0; i < mixBitrates.size(); ++i) {
            if ((extraAudioMixes_ & (1LL << i)) != 0) {
                auto key = QStringLiteral("Track%1Bitrate").arg(i + 1).toLatin1();
                auto bitrate = config_get_int(profile, "AdvOut", key.constData());
                mixBitrates[i] = bitrate > 0 && bitrate <= 1024 ? static_cast<int>(bitrate) : 160;
            }
        }
        configureNextStart(mixBitrates);
        obs_frontend_set_streaming_service(route_.get());
        obs_frontend_streaming_start();
        configureNextStart({});
        if (obs_frontend_get_streaming_service() == route_.get())
            obs_frontend_set_streaming_service(original.get());
        auto output = currentOutput();
        if (!isDelayOutput(output.get()) || obs_output_get_service(output.get()) != route_.get()) {
            startIssued_ = false;
            uiError_ = tr("OBS did not start the Dynamic Delay output. Check OBS stream settings.");
        }
        QTimer::singleShot(15'000, this, [this] {
            startIssued_ = false;
            refresh();
        });
        refresh();
    }

    ServiceRef route_{nullptr, obs_service_release};
    std::array<obs_hotkey_id, hotkeyNames.size()> hotkeys_{};
    long long extraAudioMixes_ = 0;
    bool hotkeysRegistered_ = false;
    bool startIssued_ = false;
    QString uiError_;
    QString dotColor_;
    QAction *startAction_ = nullptr;
    QAction *liveBufferingAction_ = nullptr;
    QDialog *diagnostics_ = nullptr;
    QLabel *diagnosticConnection_ = nullptr;
    QLabel *diagnosticMemory_ = nullptr;
    QLabel *diagnosticDetail_ = nullptr;
    QLabel *state_ = new QLabel;
    QLabel *effectiveCaption_ = new QLabel;
    QLabel *effective_ = new QLabel;
    QLabel *ramWarning_ = new QLabel;
    QFrame *statusDot_ = new QFrame;
    QPushButton *action_ = new QPushButton;
    QSpinBox *seconds_ = new QSpinBox;
    QSlider *slider_ = new QSlider(Qt::Horizontal);
    std::array<QPushButton *, delayPresets.size()> presetButtons_{};
    std::size_t capacityBytes_ = Options{}.capacity;
    Screen holdingScreen_ = Screen::Black;
    bool liveWhileBuffering_ = true;
    QString mediaPath_;
    QCheckBox *countdown_ = new QCheckBox(tr("Show countdown to viewers"));
};

QPointer<Dock> dock;

void frontendEvent(enum obs_frontend_event event, void *)
{
    if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
        char *path = obs_module_config_path(nullptr);
        if (path)
            os_mkdirs(path);
        bfree(path);
        auto widget = std::make_unique<Dock>();
        if (obs_frontend_add_dock_by_id(dockId, "Dynamic Delay", widget.get()))
            dock = widget.release();
    } else if (event == OBS_FRONTEND_EVENT_EXIT) {
        if (dock)
            dock->shutdown();
    } else if (dock && (event == OBS_FRONTEND_EVENT_STREAMING_STARTED || event == OBS_FRONTEND_EVENT_STREAMING_STOPPED ||
                        event == OBS_FRONTEND_EVENT_PROFILE_CHANGED)) {
        dock->streamEvent(event);
    }
}
}

bool obs_module_load()
{
    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0)
        return false;
#if defined(MBEDTLS_THREADING_ALT)
    mbedtls_threading_set_alt(tlsInit, tlsFree, tlsLock, tlsUnlock);
#endif
    delay::registerOutput();
    delay::registerService();
    obs_frontend_add_event_callback(frontendEvent, nullptr);
    blog(LOG_INFO, "[Dynamic Delay] Native RTMP output registered");
    return true;
}

void obs_module_unload()
{
    obs_frontend_remove_event_callback(frontendEvent, nullptr);
#if defined(MBEDTLS_THREADING_ALT)
    mbedtls_threading_free_alt();
#endif
    WSACleanup();
}
