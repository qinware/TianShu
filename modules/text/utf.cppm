module;

#include <tianshu/text/utf.hpp>

export module TianShu.Text.Utf;

export namespace TianShu::Text::Utf {
using TianShu::Text::Utf::TranscodeStatus;
using TianShu::Text::Utf::OffsetMapping;
using TianShu::Text::Utf::TranscodeResult;
using TianShu::Text::Utf::validate;
using TianShu::Text::Utf::transcode;
using TianShu::Text::Utf::map_input_offset;
}
