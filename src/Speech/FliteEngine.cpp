#include "Speech/FliteEngine.hpp"

#include <csetjmp>

extern "C" {
#include "cst_audio.h"
#include "cst_error.h"
#include "cst_wave.h"
#include "flite.h"
}

namespace bstts {
namespace {

struct StreamContext {
  ISampleSink* sink = nullptr;
  bool cancelled = false;
  int sampleRate = 0;
};

int onStreamChunk(const cst_wave* wave, int start, int size, int /*last*/,
                  cst_audio_streaming_info* info) {
  auto* ctx = static_cast<StreamContext*>(info->userdata);
  if (ctx->sampleRate == 0) ctx->sampleRate = wave->sample_rate;
  if (ctx->cancelled) return CST_AUDIO_STREAM_STOP;
  if (size > 0 && !ctx->sink->onSamples(wave->samples + start, static_cast<std::size_t>(size))) {
    ctx->cancelled = true;
    return CST_AUDIO_STREAM_STOP;
  }
  return CST_AUDIO_STREAM_CONT;
}

// Flite's default cst_error() calls exit(-1), which would take the whole game down.
// Setting cst_errjmp turns errors into a longjmp back to here. These functions must
// not own objects with destructors, because longjmp would skip them. A caught error
// can leak that utterance's Flite allocations, which is why callers stop using the
// engine after repeated failures rather than retrying forever.
bool guardedSynth(const char* text, cst_voice* voice) {
  jmp_buf env;
  cst_errjmp = &env;
  if (setjmp(env) != 0) {
    cst_errjmp = nullptr;
    return false;
  }
  cst_utterance* utterance = flite_synth_text(text, voice);
  // Audio was already delivered by the streaming callback, so skip the extra copy
  // flite_text_to_wave() would make of the finished wave.
  delete_utterance(utterance);
  cst_errjmp = nullptr;
  return true;
}

cst_voice* guardedRegister(FliteEngine::RegisterVoiceFn registerVoice) {
  jmp_buf env;
  cst_errjmp = &env;
  if (setjmp(env) != 0) {
    cst_errjmp = nullptr;
    return nullptr;
  }
  flite_init();
  cst_voice* voice = registerVoice(nullptr);
  cst_errjmp = nullptr;
  return voice;
}

// Discards the warm-up output but records the voice's sample rate.
class NullSink final : public ISampleSink {
 public:
  bool onSamples(const std::int16_t*, std::size_t) override { return true; }
};

}  // namespace

FliteEngine::FliteEngine(const Voice* voices, std::size_t count, std::size_t initial) noexcept
    : voices_(voices),
      count_(count < kMaxVoices ? count : kMaxVoices),
      requested_(initial < count_ ? initial : 0),
      current_(requested_.load()) {}

void FliteEngine::selectVoice(std::size_t index) noexcept {
  if (index < count_) requested_.store(index, std::memory_order_relaxed);
}

bool FliteEngine::load(std::size_t index) {
  Loaded& slot = loaded_[index];
  if (slot.voice != nullptr) return true;
  cst_voice* voice = guardedRegister(voices_[index].registerVoice);
  if (voice == nullptr) return false;

  cst_audio_streaming_info* streamInfo = new_audio_streaming_info();
  streamInfo->asc = onStreamChunk;
  // The feature value takes ownership of streamInfo for the voice's lifetime.
  feat_set(voice->features, "streaming_info", audio_streaming_info_val(streamInfo));

  StreamContext ctx;
  NullSink nullSink;
  ctx.sink = &nullSink;
  streamInfo->userdata = &ctx;
  const bool warmed = guardedSynth("Ready.", voice);
  streamInfo->userdata = nullptr;
  // Every voice plays through the one audio clip, so they must all share its sample rate.
  if (!warmed || ctx.sampleRate <= 0 || (sampleRate_ != 0 && ctx.sampleRate != sampleRate_)) return false;
  // Written by the first load only: the game reads it once that load is published.
  if (sampleRate_ == 0) sampleRate_ = ctx.sampleRate;
  slot = {voice, streamInfo, 0.0f};
  return true;
}

bool FliteEngine::initialize() { return load(current_); }

SynthStatus FliteEngine::synthesize(const char* text, const SynthOptions& options,
                                    ISampleSink& sink) {
  const std::size_t wanted = requested_.load(std::memory_order_relaxed);
  if (wanted != current_) {
    if (load(wanted)) {
      current_ = wanted;
    } else {
      requested_.store(current_, std::memory_order_relaxed);  // Don't retry it on every message.
    }
  }
  Loaded& slot = loaded_[current_];
  if (slot.voice == nullptr) return SynthStatus::Failed;

  if (options.rate != slot.appliedRate && options.rate > 0.0f) {
    // duration_stretch changes timing without changing pitch.
    feat_set_float(slot.voice->features, "duration_stretch", 1.0f / options.rate);
    slot.appliedRate = options.rate;
  }

  StreamContext ctx;
  ctx.sink = &sink;
  ctx.sampleRate = sampleRate_;
  slot.streamInfo->userdata = &ctx;
  const bool ok = guardedSynth(text, slot.voice);
  slot.streamInfo->userdata = nullptr;

  if (!ok) {
    ++caughtErrors_;
    return SynthStatus::Failed;
  }
  return ctx.cancelled ? SynthStatus::Cancelled : SynthStatus::Ok;
}

}  // namespace bstts
