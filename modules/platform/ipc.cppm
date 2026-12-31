module;

#include <tianshu/ipc.hpp>

export module TianShu.IPC;

export namespace TianShu::IPC {
using TianShu::IPC::EndpointMode;
using TianShu::IPC::EndpointCapabilities;
using TianShu::IPC::EndpointPairOptions;
using TianShu::IPC::IpcErrc;
using TianShu::IPC::IpcError;
using TianShu::IPC::TransferMode;
using TianShu::IPC::AttachmentTransferState;
using TianShu::IPC::LocalHandleDisposition;
using TianShu::IPC::AttachmentReceiptEntry;
using TianShu::IPC::HandleTransferReceipt;
using TianShu::IPC::ReceivedMessage;
using TianShu::IPC::Endpoint;
}
