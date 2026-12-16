/******************************************************************************
    Copyright (C) 2023 by Lain Bailey <lain@obsproject.com>
                          Zachary Lund <admin@computerquip.com>
                          Philippe Groarke <philippe.groarke@gmail.com>

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
******************************************************************************/

#include "OBSBasic.hpp"

#include <components/UIValidation.hpp>
#ifdef YOUTUBE_ENABLED
#include <docks/YouTubeAppDock.hpp>
#include <utility/YoutubeApiWrappers.hpp>
#endif

#include <qt-wrappers.hpp>
#include <utility/MultiStreamManager.hpp>
#include <dialogs/StreamDestinationDialog.hpp>
#include <workspaces/WorkspaceModel.hpp>
#include <panels/WorkspacePanel.hpp>
#include <utility/HKFeatures.hpp>
#include <QTimer>
#include <QFileInfo>
#include <algorithm>

#define STREAMING_START "==== Streaming Start ==============================================="
#define STREAMING_STOP "==== Streaming Stop ================================================"

void OBSBasic::DisplayStreamStartError()
{
	RestoreStreamSessionWorkspaceVideo();
	QString message = !outputHandler->lastError.empty() ? QTStr(outputHandler->lastError.c_str())
							    : QTStr("Output.StartFailedGeneric");

	emit StreamingStopped();

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	QMessageBox::critical(this, QTStr("Output.StartStreamFailed"), message);
}

void OBSBasic::StartStreaming()
{
	if (outputHandler->StreamingActive()) {
		return;
	}
	if (MultiStreamManager::Instance().HasActiveOutputs()) {
		ShowStatusBarMessage(QString::fromUtf8("جارٍ إكمال إرسال البث السابق…"));
		return;
	}
	if (disableOutputsRef) {
		return;
	}

	if (auth && auth->broadcastFlow()) {
		if (!broadcastActive && !broadcastReady) {
			QMessageBox no_broadcast(this);
			no_broadcast.setText(QTStr("Output.NoBroadcast.Text"));
			QPushButton *SetupBroadcast =
				no_broadcast.addButton(QTStr("Basic.Main.SetupBroadcast"), QMessageBox::YesRole);
			no_broadcast.setDefaultButton(SetupBroadcast);
			no_broadcast.addButton(QTStr("Close"), QMessageBox::NoRole);
			no_broadcast.setIcon(QMessageBox::Information);
			no_broadcast.setWindowTitle(QTStr("Output.NoBroadcast.Title"));
			no_broadcast.exec();

			if (no_broadcast.clickedButton() == SetupBroadcast) {
				QMetaObject::invokeMethod(this, &OBSBasic::SetupBroadcast);
			}
			return;
		}
	}

	emit StreamingPreparing();

	if (sysTrayStream) {
		sysTrayStream->setEnabled(false);
		sysTrayStream->setText("Basic.Main.PreparingStream");
	}

	auto finish_stream_setup = [&](bool setupStreamingResult) {
		if (!setupStreamingResult) {
			DisplayStreamStartError();
			return;
		}

		OnEvent(OBS_FRONTEND_EVENT_STREAMING_STARTING);

		SaveProjectDeferred();

		emit StreamingStarting(autoStartBroadcast);

		if (sysTrayStream) {
			sysTrayStream->setText("Basic.Main.Connecting");
		}

		if (!outputHandler->StartStreaming(service)) {
			DisplayStreamStartError();
			return;
		}

		if (autoStartBroadcast) {
			emit BroadcastStreamStarted(autoStopBroadcast);
			broadcastActive = true;
		}

		bool recordWhenStreaming =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
		if (recordWhenStreaming) {
			StartRecording();
		}

		bool replayBufferWhileStreaming =
			config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
		if (replayBufferWhileStreaming) {
			StartReplayBuffer();
		}

#ifdef YOUTUBE_ENABLED
		if (!autoStartBroadcast)
			OBSBasic::ShowYouTubeAutoStartWarning();
#endif
	};

	setupStreamingGuard = outputHandler->SetupStreaming(service, finish_stream_setup);
}

void OBSBasic::StopStreaming()
{
	SaveProject();

	MultiStreamManager::Instance().StopAllOutputs();

	if (outputHandler->StreamingActive()) {
		// Repeated normal stop requests must not discard queued packets.
		outputHandler->StopStreaming(false);
	}

	// special case: force reset broadcast state if
	// no autostart and no autostop selected
	if (!autoStartBroadcast && !broadcastActive) {
		broadcastActive = false;
		autoStartBroadcast = true;
		autoStopBroadcast = true;
		broadcastReady = false;
	}

	if (autoStopBroadcast) {
		broadcastActive = false;
		broadcastReady = false;
	}

	emit BroadcastStreamReady(broadcastReady);

	OnDeactivate();

	bool recordWhenStreaming = config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
	bool keepRecordingWhenStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops");
	if (recordWhenStreaming && !keepRecordingWhenStreamStops) {
		StopRecording();
	}

	bool replayBufferWhileStreaming =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
	bool keepReplayBufferStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops");
	if (replayBufferWhileStreaming && !keepReplayBufferStreamStops) {
		StopReplayBuffer();
	}
}

void OBSBasic::ForceStopStreaming()
{
	SaveProject();

	MultiStreamManager::Instance().StopAllOutputs(true);

	if (outputHandler->StreamingActive()) {
		outputHandler->StopStreaming(true);
	}

	// special case: force reset broadcast state if
	// no autostart and no autostop selected
	if (!autoStartBroadcast && !broadcastActive) {
		broadcastActive = false;
		autoStartBroadcast = true;
		autoStopBroadcast = true;
		broadcastReady = false;
	}

	if (autoStopBroadcast) {
		broadcastActive = false;
		broadcastReady = false;
	}

	emit BroadcastStreamReady(broadcastReady);

	OnDeactivate();

	bool recordWhenStreaming = config_get_bool(App()->GetUserConfig(), "BasicWindow", "RecordWhenStreaming");
	bool keepRecordingWhenStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepRecordingWhenStreamStops");
	if (recordWhenStreaming && !keepRecordingWhenStreamStops) {
		StopRecording();
	}

	bool replayBufferWhileStreaming =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "ReplayBufferWhileStreaming");
	bool keepReplayBufferStreamStops =
		config_get_bool(App()->GetUserConfig(), "BasicWindow", "KeepReplayBufferStreamStops");
	if (replayBufferWhileStreaming && !keepReplayBufferStreamStops) {
		StopReplayBuffer();
	}
}

void OBSBasic::StreamDelayStarting(int sec)
{
	emit StreamingStarted(true);

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StopStreaming"));
		sysTrayStream->setEnabled(true);
	}

	ui->statusbar->StreamDelayStarting(sec);

	OnActivate();
}

void OBSBasic::StreamDelayStopping(int sec)
{
	emit StreamingStopped(true);

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	ui->statusbar->StreamDelayStopping(sec);

	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPING);
}

void OBSBasic::StreamingStart()
{
	emit StreamingStarted();
	OBSOutputAutoRelease output = obs_frontend_get_streaming_output();
	ui->statusbar->StreamStarted(output);

	if (output) {
		obs_encoder_t *vEnc = obs_output_get_video_encoder(output);
		obs_encoder_t *aEnc = obs_output_get_audio_encoder(output, 0);
		std::string workspaceId;
		if (workspaceManager_ && workspaceManager_->GetActive()) {
			workspaceId = workspaceManager_->GetActive()->id;
		}
		MultiStreamManager::Instance().StartSecondaryForActiveSession(vEnc, aEnc, workspaceId);
	}

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StopStreaming"));
		sysTrayStream->setEnabled(true);
	}

#ifdef YOUTUBE_ENABLED
	if (!autoStartBroadcast) {
		// get a current stream key
		obs_service_t *service_obj = GetService();
		OBSDataAutoRelease settings = obs_service_get_settings(service_obj);
		std::string key = obs_data_get_string(settings, "stream_id");
		if (!key.empty() && !youtubeStreamCheckThread) {
			youtubeStreamCheckThread = CreateQThread([this, key] { YoutubeStreamCheck(key); });
			youtubeStreamCheckThread->setObjectName("YouTubeStreamCheckThread");
			youtubeStreamCheckThread->start();
		}
	}
#endif

	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STARTED);

	OnActivate();

#ifdef YOUTUBE_ENABLED
	if (YouTubeAppDock::IsYTServiceSelected()) {
		youtubeAppDock->IngestionStarted();
	}
#endif

	blog(LOG_INFO, STREAMING_START);
}

void OBSBasic::StreamStopping()
{
	emit StreamingStopping();

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StoppingStreaming"));
	}

	streamingStopping = true;
	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPING);
}

void OBSBasic::StreamingStop(int code, QString last_error)
{
	const char *errorDescription = "";
	DStr errorMessage;
	bool use_last_error = false;
	bool encode_error = false;
	bool should_reconnect = false;

	/* Ignore stream key error for multitrack output if its internal reconnect handling is active. */
	if (code == OBS_OUTPUT_INVALID_STREAM && outputHandler->multitrackVideo &&
	    outputHandler->multitrackVideo->RestartOnError()) {
		code = OBS_OUTPUT_SUCCESS;
		should_reconnect = true;
	}

	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
		errorDescription = Str("Output.ConnectFail.BadPath");
		break;

	case OBS_OUTPUT_CONNECT_FAILED:
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.ConnectFailed");
		break;

	case OBS_OUTPUT_INVALID_STREAM:
		errorDescription = Str("Output.ConnectFail.InvalidStream");
		break;

	case OBS_OUTPUT_ENCODE_ERROR:
		encode_error = true;
		break;

	case OBS_OUTPUT_HDR_DISABLED:
		errorDescription = Str("Output.ConnectFail.HdrDisabled");
		break;

	default:
	case OBS_OUTPUT_ERROR:
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.Error");
		break;

	case OBS_OUTPUT_DISCONNECTED:
		/* doesn't happen if output is set to reconnect.  note that
		 * reconnects are handled in the output, not in the UI */
		use_last_error = true;
		errorDescription = Str("Output.ConnectFail.Disconnected");
	}

	if (use_last_error && !last_error.isEmpty()) {
		dstr_printf(errorMessage, "%s\n\n%s", errorDescription, QT_TO_UTF8(last_error));
	} else {
		dstr_copy(errorMessage, errorDescription);
	}

	ui->statusbar->StreamStopped();

	emit StreamingStopped();

	if (sysTrayStream) {
		sysTrayStream->setText(QTStr("Basic.Main.StartStreaming"));
		sysTrayStream->setEnabled(true);
	}

	streamingStopping = false;
	ReleaseVideoStreamEndWatch();
	MultiStreamManager::Instance().StopAllOutputs();
	OnEvent(OBS_FRONTEND_EVENT_STREAMING_STOPPED);

	OnDeactivate();
	RestoreStreamSessionWorkspaceVideo();

#ifdef YOUTUBE_ENABLED
	if (YouTubeAppDock::IsYTServiceSelected()) {
		youtubeAppDock->IngestionStopped();
	}
#endif

	blog(LOG_INFO, STREAMING_STOP);

	if (encode_error) {
		QString msg = last_error.isEmpty() ? QTStr("Output.StreamEncodeError.Msg")
						   : QTStr("Output.StreamEncodeError.Msg.LastError").arg(last_error);
		OBSMessageBox::information(this, QTStr("Output.StreamEncodeError.Title"), msg);

	} else if (code != OBS_OUTPUT_SUCCESS && isVisible()) {
		OBSMessageBox::information(this, QTStr("Output.ConnectFail.Title"), QT_UTF8(errorMessage));

	} else if (code != OBS_OUTPUT_SUCCESS && !isVisible()) {
		SysTrayNotify(QT_UTF8(errorDescription), QSystemTrayIcon::Warning);
	}

	// Reset broadcast button state/text
	if (!broadcastActive) {
		SetBroadcastFlowEnabled(auth && auth->broadcastFlow());
	}
	if (should_reconnect) {
		QMetaObject::invokeMethod(this, &OBSBasic::StartStreaming, Qt::QueuedConnection);
	}
}

static const char *kVideoStreamSourceName = "ملف بث الفيديو";

void OBSBasic::ReleaseVideoStreamEndWatch()
{
	videoStreamEndedSignal_.Disconnect();
}

bool OBSBasic::PrepareVideoStreamSource()
{
	const OBSWorkspace *ws = workspaceManager_ ? workspaceManager_->GetActive() : nullptr;
	if (!ws || !ws->is_video_stream) {
		return true;
	}
	if (ws->video_file.empty() || !QFileInfo::exists(QString::fromStdString(ws->video_file))) {
		ShowStatusBarMessage(QString::fromUtf8("اختر ملف الفيديو أولاً."));
		return false;
	}

	OBSSourceAutoRelease sceneSource = obs_frontend_get_current_scene();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (!scene) {
		return false;
	}

	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_bool(settings, "is_local_file", true);
	obs_data_set_string(settings, "local_file", ws->video_file.c_str());
	obs_data_set_bool(settings, "looping", false);
	obs_data_set_bool(settings, "close_when_inactive", false);
	obs_data_set_bool(settings, "restart_on_activate", false);

	OBSSourceAutoRelease media = obs_get_source_by_name(kVideoStreamSourceName);
	if (media) {
		obs_source_update(media, settings);
	} else {
		media = obs_source_create("ffmpeg_source", kVideoStreamSourceName, settings, nullptr);
		if (!media) {
			return false;
		}
	}

	obs_sceneitem_t *item = obs_scene_find_source(scene, kVideoStreamSourceName);
	if (!item) {
		item = obs_scene_add(scene, media);
		if (!item) {
			return false;
		}
		obs_video_info ovi;
		if (obs_get_video_info(&ovi)) {
			vec2 pos = {ovi.base_width / 2.0f, ovi.base_height / 2.0f};
			vec2 bounds = {(float)ovi.base_width, (float)ovi.base_height};
			obs_sceneitem_set_alignment(item, OBS_ALIGN_CENTER);
			obs_sceneitem_set_pos(item, &pos);
			obs_sceneitem_set_bounds_type(item, OBS_BOUNDS_SCALE_INNER);
			obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
			obs_sceneitem_set_bounds(item, &bounds);
		}
	}
	obs_sceneitem_set_visible(item, true);

	// End the broadcast shortly after the video ends so the encoders can flush the last frames.
	videoStreamEndedSignal_.Disconnect();
	videoStreamEndedSignal_.Connect(
		obs_source_get_signal_handler(media), "media_ended",
		[](void *data, calldata_t *) {
			auto *window = static_cast<OBSBasic *>(data);
			QMetaObject::invokeMethod(
				window,
				[window]() {
					QTimer::singleShot(3000, window, [window]() {
						if (window->outputHandler && window->outputHandler->StreamingActive()) {
							blog(LOG_INFO, "[HK] Video ended; stopping the video stream");
							window->StopStreaming();
						}
					});
				},
				Qt::QueuedConnection);
		},
		this);

	obs_source_media_restart(media);
	return true;
}

void OBSBasic::ApplyHKFeatures()
{
	if (workspacePanel_) {
		workspacePanel_->RefreshAll();
	}
}

void OBSBasic::SetFixedWorkspaceResolution(uint32_t cx, uint32_t cy)
{
	// Never resize the canvas under a running stream or recording.
	if (outputHandler && outputHandler->Active()) {
		return;
	}
	if (workspacePanel_) {
		workspacePanel_->SetFixedResolution(cx, cy);
	}
}

void OBSBasic::StreamActionTriggered()
{
	if (outputHandler->StreamingActive()) {
		bool confirm = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStoppingStream");

#ifdef YOUTUBE_ENABLED
		if (isVisible() && auth && IsYouTubeService(auth->service()) && autoStopBroadcast) {
			QMessageBox::StandardButton button = OBSMessageBox::question(
				this, QTStr("ConfirmStop.Title"), QTStr("YouTube.Actions.AutoStopStreamingWarning"),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No) {
				return;
			}

			confirm = false;
		}
#endif
		if (confirm && isVisible()) {
			QMessageBox::StandardButton button =
				OBSMessageBox::question(this, QTStr("ConfirmStop.Title"), QTStr("ConfirmStop.Text"),
							QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No) {
				return;
			}
		}

		StopStreaming();
	} else {
		const OBSWorkspace *videoWs = workspaceManager_ ? workspaceManager_->GetActive() : nullptr;
		const bool videoStreamMode = videoWs && videoWs->is_video_stream;
		if (videoStreamMode && workspacePanel_ && !workspacePanel_->EnsureVideoFile()) {
			return;
		}

		// A video stream always has a source (the video), so the empty-scene warning does not apply.
		if (!videoStreamMode && !UIValidation::NoSourcesConfirmation(this)) {
			return;
		}

		auto &msMgr = MultiStreamManager::Instance();
		QList<MultiStreamTarget> configuredTargets = msMgr.GetSavedTargets();

		if (!configuredTargets.isEmpty()) {
			const OBSWorkspace *activeWorkspace = workspaceManager_ ? workspaceManager_->GetActive()
										: nullptr;
			const uint32_t currentCX = activeWorkspace ? activeWorkspace->video.base_cx : 1920;
			const uint32_t currentCY = activeWorkspace ? activeWorkspace->video.base_cy : 1080;
			StreamDestinationDialog destDialog(configuredTargets, currentCX, currentCY, this);
			if (destDialog.exec() != QDialog::Accepted) {
				return;
			}
			QStringList selectedIds = destDialog.GetSelectedTargetIds();
			if (selectedIds.isEmpty()) {
				return;
			}
			msMgr.SetActiveSessionIds(selectedIds);
			QMap<QString, QSize> chosenResolutions = destDialog.GetSelectedResolutions();
			if (!HKFeatures::ResolutionControl()) {
				// Fixed canvas size: every destination follows the current workspace size.
				for (auto it = chosenResolutions.begin(); it != chosenResolutions.end(); ++it) {
					it.value() = QSize(0, 0);
				}
			}
			for (auto it = chosenResolutions.cbegin(); it != chosenResolutions.cend(); ++it) {
				msMgr.SetTargetResolution(it.key(), static_cast<uint32_t>(it.value().width()),
							  static_cast<uint32_t>(it.value().height()));
			}
			msMgr.Save();

			QString primaryId = selectedIds.first();
			MultiStreamTarget primTarget = msMgr.GetTarget(primaryId);
			if (primTarget.cx > 0 && primTarget.cy > 0 && workspaceManager_) {
				const auto *actWs = workspaceManager_->GetActive();
				if (actWs &&
				    (actWs->video.base_cx != primTarget.cx || actWs->video.base_cy != primTarget.cy)) {
					streamSessionWorkspaceId_ = actWs->id;
					streamSessionVideoOverrideActive_ = true;
					OBSWorkspace sessionWorkspace = *actWs;
					sessionWorkspace.video.base_cx = primTarget.cx;
					sessionWorkspace.video.base_cy = primTarget.cy;
					sessionWorkspace.video.output_cx = primTarget.cx;
					sessionWorkspace.video.output_cy = primTarget.cy;
					ApplyWorkspaceVideo(sessionWorkspace);
				}
			}
			// Keep the same logical scene selected while binding its backing scene to
			// the chosen session format.
			if (workspaceManager_) {
				const OBSWorkspace *ws = workspaceManager_->GetActive();
				if (ws) {
					OBSSource currentScene = GetCurrentSceneSource();
					std::string logicalName = currentScene
									  ? OBSWorkspaceManager::GetLogicalSceneName(
										    obs_source_get_name(currentScene))
									  : std::string();
					if (logicalName.empty() || std::find(ws->scenes.begin(), ws->scenes.end(),
									     logicalName) == ws->scenes.end()) {
						logicalName = !ws->active_scene.empty()
								      ? ws->active_scene
								      : (!ws->scenes.empty() ? ws->scenes.front()
											     : std::string());
					}
					if (!logicalName.empty()) {
						const std::string aspect = OBSWorkspaceManager::GetAspectRatioKey(
							primTarget.cx, primTarget.cy);
						const std::string backingName =
							OBSWorkspaceManager::GetOrCreateBackingScene(logicalName,
												     aspect, ws->id,
												     primTarget.cx,
												     primTarget.cy);
						obs_source_t *targetScene = obs_get_source_by_name(backingName.c_str());
						if (targetScene) {
							obs_frontend_set_current_scene(targetScene);
							obs_source_release(targetScene);
							workspaceManager_->SetActiveScene(ws->id, logicalName);
							workspaceManager_->ApplySceneTextColors(ws->id, logicalName);
						}
					}
				}
			}

			OBSServiceAutoRelease primarySvc = msMgr.CreateServiceForTarget(primaryId);
			if (primarySvc) {
				SetService(primarySvc);
				SaveService();
			} else {
				RestoreStreamSessionWorkspaceVideo();
				ShowStatusBarMessage(QString::fromUtf8("تعذر إعداد اتصال منصة البث."));
				return;
			}
		} else {
			QMessageBox msgBox(this);
			msgBox.setWindowTitle(QString::fromUtf8("إعدادات البث المباشر"));
			msgBox.setText(QString::fromUtf8(
				"أضف مفتاح البث لمنصة واحدة على الأقل (يوتيوب أو فيسبوك أو تيكتوك أو إنستغرام)، ثم اختر الوجهة والمقاس عند بدء البث."));
			msgBox.setIcon(QMessageBox::Warning);
			QPushButton *btnSettings =
				msgBox.addButton(QString::fromUtf8("فتح الإعدادات"), QMessageBox::AcceptRole);
			msgBox.addButton(QString::fromUtf8("إلغاء"), QMessageBox::RejectRole);
			msgBox.exec();
			if (msgBox.clickedButton() == btnSettings) {
				on_action_Settings_triggered();
			}
			return;
		}

		Auth *auth = GetAuth();

		auto action = (auth && auth->external()) ? StreamSettingsAction::ContinueStream
							 : UIValidation::StreamSettingsConfirmation(this, service);
		switch (action) {
		case StreamSettingsAction::ContinueStream:
			break;
		case StreamSettingsAction::OpenSettings:
			on_action_Settings_triggered();
			return;
		case StreamSettingsAction::Cancel:
			return;
		}

		bool confirm = config_get_bool(App()->GetUserConfig(), "BasicWindow", "WarnBeforeStartingStream");

		bool bwtest = false;

		if (this->auth) {
			OBSDataAutoRelease settings = obs_service_get_settings(service);
			bwtest = obs_data_get_bool(settings, "bwtest");
			// Disable confirmation if this is going to open broadcast setup
			if (auth && auth->broadcastFlow() && !broadcastReady && !broadcastActive) {
				confirm = false;
			}
		}

		if (bwtest && isVisible()) {
			QMessageBox::StandardButton button = OBSMessageBox::question(this, QTStr("ConfirmBWTest.Title"),
										     QTStr("ConfirmBWTest.Text"));

			if (button == QMessageBox::No) {
				return;
			}
		} else if (confirm && isVisible()) {
			QMessageBox::StandardButton button =
				OBSMessageBox::question(this, QTStr("ConfirmStart.Title"), QTStr("ConfirmStart.Text"),
							QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

			if (button == QMessageBox::No) {
				return;
			}
		}

		if (videoStreamMode && !PrepareVideoStreamSource()) {
			RestoreStreamSessionWorkspaceVideo();
			return;
		}

		StartStreaming();
	}
}

bool OBSBasic::StreamingActive()
{
	if (!outputHandler) {
		return false;
	}
	return outputHandler->StreamingActive();
}
