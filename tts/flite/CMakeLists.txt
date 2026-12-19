# Flite, built as static libraries from a pinned upstream revision.
#
# The source is fetched at configure time instead of being committed because the
# full tree is about 80 MiB. A Git commit hash is a content pin, so a tampered or
# moved upstream fails the checkout rather than silently changing the build.
#
# Only US English and the three voices below are compiled. CST_NO_SOCKETS removes
# Flite's URL/socket code, so nothing in here can fetch a chat-supplied URL, and
# SSML is never reached because the adapter only calls flite_synth_text().

set(BSTTS_FLITE_REPO "https://github.com/festvox/flite.git")
set(BSTTS_FLITE_SHA "6c9f20dc915b17f5619340069889db0aa007fcdc")

set(FLITE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(FLITE_STAMP "${FLITE_DIR}/.bstts-pinned-sha")

function(_flite_read_stamp output)
    set(_sha "")
    if(EXISTS "${FLITE_STAMP}")
        file(READ "${FLITE_STAMP}" _sha)
        string(STRIP "${_sha}" _sha)
    endif()
    set(${output} "${_sha}" PARENT_SCOPE)
endfunction()

function(_flite_fetch)
    # The two game builds share the checkout. Recheck after waiting for a concurrent fetch.
    file(LOCK "${CMAKE_CURRENT_SOURCE_DIR}/.flite-fetch.lock" GUARD FUNCTION TIMEOUT 300)
    _flite_read_stamp(_flite_have_sha)
    if(_flite_have_sha STREQUAL BSTTS_FLITE_SHA)
        return()
    endif()

    find_package(Git REQUIRED)
    message(STATUS "Fetching Flite ${BSTTS_FLITE_SHA}")
    file(REMOVE_RECURSE "${FLITE_DIR}")
    file(MAKE_DIRECTORY "${FLITE_DIR}")
    foreach(_cmd
            "init;-q"
            "remote;add;origin;${BSTTS_FLITE_REPO}"
            "-c;core.autocrlf=false;fetch;-q;--depth;1;origin;${BSTTS_FLITE_SHA}"
            "-c;core.autocrlf=false;-c;advice.detachedHead=false;checkout;-q;FETCH_HEAD")
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" ${_cmd}
            WORKING_DIRECTORY "${FLITE_DIR}"
            RESULT_VARIABLE _flite_rc)
        if(NOT _flite_rc EQUAL 0)
            message(FATAL_ERROR "Fetching Flite failed at: git ${_cmd}")
        endif()
    endforeach()
    file(WRITE "${FLITE_STAMP}" "${BSTTS_FLITE_SHA}\n")
endfunction()

_flite_read_stamp(_flite_have_sha)
if(NOT _flite_have_sha STREQUAL BSTTS_FLITE_SHA)
    _flite_fetch()
endif()

function(_flite_sources out dir)
    set(_list "")
    foreach(_f IN LISTS ARGN)
        list(APPEND _list "${FLITE_DIR}/${dir}/${_f}")
    endforeach()
    set(${out} ${${out}} ${_list} PARENT_SCOPE)
endfunction()

set(FLITE_CORE_SOURCES "")
_flite_sources(FLITE_CORE_SOURCES src/audio auclient.c audio.c au_none.c au_streaming.c)
_flite_sources(FLITE_CORE_SOURCES src/cg
    cst_cg.c cst_cg_load_voice.c cst_cg_map.c cst_mlpg.c cst_mlsa.c cst_spamf0.c cst_vc.c)
_flite_sources(FLITE_CORE_SOURCES src/hrg
    cst_ffeature.c cst_item.c cst_rel_io.c cst_relation.c cst_utterance.c)
_flite_sources(FLITE_CORE_SOURCES src/lexicon cst_lexicon.c cst_lts.c cst_lts_rewrites.c)
_flite_sources(FLITE_CORE_SOURCES src/regex cst_regex.c regexp.c regsub.c)
_flite_sources(FLITE_CORE_SOURCES src/speech
    cst_lpcres.c cst_track.c cst_track_io.c cst_wave.c cst_wave_io.c cst_wave_utils.c
    g721.c g723_24.c g723_40.c g72x.c rateconv.c)
_flite_sources(FLITE_CORE_SOURCES src/stats cst_cart.c cst_ss.c cst_viterbi.c)
_flite_sources(FLITE_CORE_SOURCES src/synth
    cst_ffeatures.c cst_phoneset.c cst_synth.c cst_utt_utils.c cst_voice.c flite.c)
_flite_sources(FLITE_CORE_SOURCES src/utils
    cst_alloc.c cst_endian.c cst_error.c cst_features.c cst_file_stdio.c cst_mmap_posix.c
    cst_string.c cst_tokenstream.c cst_val.c cst_val_const.c cst_val_user.c cst_wchar.c)
_flite_sources(FLITE_CORE_SOURCES src/wavesynth
    cst_clunits.c cst_diphone.c cst_reflpc.c cst_sigpr.c cst_sts.c cst_units.c)
_flite_sources(FLITE_CORE_SOURCES lang/usenglish
    us_aswd.c us_dur_stats.c us_durz_cart.c us_expand.c us_f0_model.c us_f0lr.c us_ffeatures.c
    us_gpos.c us_int_accent_cart.c us_int_tone_cart.c us_nums_cart.c us_phoneset.c
    us_phrasing_cart.c us_pos_cart.c us_text.c usenglish.c)
# cmu_lex_data.c and cmu_lex_entries.c #include the remaining raw table files.
_flite_sources(FLITE_CORE_SOURCES lang/cmulex
    cmu_lex.c cmu_lex_data.c cmu_lex_entries.c cmu_lts_model.c cmu_lts_rules.c cmu_postlex.c)

add_library(bstts_flite STATIC ${FLITE_CORE_SOURCES})
target_include_directories(bstts_flite SYSTEM PUBLIC
    "${FLITE_DIR}/include"
    "${FLITE_DIR}/lang/usenglish"
    "${FLITE_DIR}/lang/cmulex")
target_include_directories(bstts_flite PRIVATE "${FLITE_DIR}/src/regex")

# Flite is decades-old C: warnings are not actionable here. Section flags let the
# final link drop the unused parts (voice dumping, file formats, and so on).
set(BSTTS_FLITE_COPTS
    -std=gnu99 -O2 -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -w
    -DCST_AUDIO_NONE -DCST_NO_SOCKETS)
target_compile_options(bstts_flite PRIVATE ${BSTTS_FLITE_COPTS})

function(bstts_add_flite_voice name)
    set(_sources "")
    foreach(_f IN LISTS ARGN)
        list(APPEND _sources "${FLITE_DIR}/lang/${name}/${_f}")
    endforeach()
    add_library(bstts_voice_${name} STATIC ${_sources})
    target_include_directories(bstts_voice_${name} PRIVATE "${FLITE_DIR}/lang/${name}")
    target_compile_options(bstts_voice_${name} PRIVATE ${BSTTS_FLITE_COPTS})
    target_link_libraries(bstts_voice_${name} PUBLIC bstts_flite)
endfunction()

# The bundled voices, all 16 kHz (see include/Speech/Voices.hpp). kal16 is the default: the
# only one that stayed inside the transient memory budget on hostile input in BSTTS's Quest 3
# measurements. The CG voices (slt, rms) sound more natural at about 20x the CPU.
bstts_add_flite_voice(cmu_us_kal16
    cmu_us_kal16.c cmu_us_kal16_diphone.c cmu_us_kal16_lpc.c cmu_us_kal16_res.c cmu_us_kal16_residx.c)
bstts_add_flite_voice(cmu_us_slt
    cmu_us_slt.c cmu_us_slt_cg.c cmu_us_slt_cg_durmodel.c cmu_us_slt_cg_f0_trees.c
    cmu_us_slt_cg_phonestate.c cmu_us_slt_cg_single_mcep_trees.c cmu_us_slt_cg_single_params.c
    cmu_us_slt_spamf0_accent.c cmu_us_slt_spamf0_accent_params.c cmu_us_slt_spamf0_phrase.c)
bstts_add_flite_voice(cmu_us_rms
    cmu_us_rms.c cmu_us_rms_cg.c cmu_us_rms_cg_durmodel.c cmu_us_rms_cg_f0_trees.c
    cmu_us_rms_cg_phonestate.c cmu_us_rms_cg_single_mcep_trees.c cmu_us_rms_cg_single_params.c
    cmu_us_rms_spamf0_accent.c cmu_us_rms_spamf0_accent_params.c cmu_us_rms_spamf0_phrase.c)
