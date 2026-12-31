module;

#include <tianshu/io/file_publication.hpp>

export module TianShu.IO.FilePublication;

export namespace TianShu::IO {
using TianShu::IO::PublicationPolicy;
using TianShu::IO::PublicationStatus;
using TianShu::IO::PublicationDurability;
using TianShu::IO::PublicationCleanup;
using TianShu::IO::PublicationErrc;
using TianShu::IO::PublicationWriteError;
using TianShu::IO::PublicationCapabilities;
using TianShu::IO::FilePublicationReceipt;
using TianShu::IO::FilePublicationOptions;
using TianShu::IO::FilePublication;
}
