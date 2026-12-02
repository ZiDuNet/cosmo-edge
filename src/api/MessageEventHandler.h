#pragma once
#include <system_error>

#include "service/event/dto/EventDto.h"
#include "service/event/dto/NotificationDto.h"

namespace cosmo::service {
class IAlarmRecordService;
class IAlgorithmQuery;
class INetworkConfig;
}  // namespace cosmo::service

namespace cosmo {

/// Handles event-related API requests: event query, alarm export, passenger flow.
class MessageEventHandler {
public:
    MessageEventHandler(service::IAlarmRecordService& alarm_service,
                        service::IAlgorithmQuery& algorithm_query, service::INetworkConfig& network_config);
    ~MessageEventHandler() = default;

    MessageEventHandler(const MessageEventHandler&)            = delete;
    MessageEventHandler& operator=(const MessageEventHandler&) = delete;

    /// Query alarm events with pagination.
    [[nodiscard]] Event::MsgPageSend Handle(Event::MsgPageRecv&& data, std::error_condition& errc) const;

    [[nodiscard]] Event::MsgDeleteSend Handle(Event::MsgDeleteRecv&& data, std::error_condition& errc) const;

    [[nodiscard]] Event::MsgSetReviewSend Handle(Event::MsgSetReviewRecv&& data,
                                                 std::error_condition& errc) const;

    [[nodiscard]] Event::MsgLayaReviewPageSend Handle(Event::MsgLayaReviewPageRecv&& data,
                                                      std::error_condition& errc) const;

    /// Export alarm events to CSV file.
    [[nodiscard]] Event::MsgExportAlarmSend Handle(Event::MsgExportAlarmRecv&& data,
                                                   std::error_condition& errc) const;

    /// Query passenger flow statistics.
    [[nodiscard]] Event::MsgQueryPassengerFlowNumberSend Handle(Event::MsgQueryPassengerFlowNumberRecv&& data,
                                                                std::error_condition& errc) const;

    [[nodiscard]] Event::MsgNotificationPageSend Handle(Event::MsgNotificationPageRecv&& data,
                                                        std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationUnreadSend Handle(Event::MsgNotificationUnreadRecv&& data,
                                                          std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationMarkReadSend Handle(Event::MsgNotificationMarkReadRecv&& data,
                                                            std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationMarkAllReadSend Handle(Event::MsgNotificationMarkAllReadRecv&& data,
                                                               std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationClearSend Handle(Event::MsgNotificationClearRecv&& data,
                                                         std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationChannelListSend Handle(Event::MsgNotificationChannelListRecv&& data,
                                                               std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationChannelSaveSend Handle(Event::MsgNotificationChannelSaveRecv&& data,
                                                               std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationChannelDeleteSend Handle(
        Event::MsgNotificationChannelDeleteRecv&& data, std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationPolicyListSend Handle(Event::MsgNotificationPolicyListRecv&& data,
                                                              std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationPolicySaveSend Handle(Event::MsgNotificationPolicySaveRecv&& data,
                                                              std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationPolicyDeleteSend Handle(Event::MsgNotificationPolicyDeleteRecv&& data,
                                                                std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationDeliveryPageSend Handle(Event::MsgNotificationDeliveryPageRecv&& data,
                                                                std::error_condition& errc) const;
    [[nodiscard]] Event::MsgNotificationOverviewSend Handle(Event::MsgNotificationOverviewRecv&& data,
                                                            std::error_condition& errc) const;

private:
    service::IAlarmRecordService& alarm_service_;
    service::IAlgorithmQuery& algorithm_query_;
    service::INetworkConfig& network_config_;
};

}  // namespace cosmo
