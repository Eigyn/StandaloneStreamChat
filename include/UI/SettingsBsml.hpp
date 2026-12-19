#pragma once

#include <string_view>

namespace StandaloneStreamChat::UI {
    // The settings screen: tabs, labels, ranges and hints.
    // Values bind to SettingsHost properties (C++ names, so camelCase ids).
    // Filters uses background containers with explicitly positioned children.
    // Reserve their full height on the tab: the outer vertical layout reads
    // size-delta-y because child-control-height is false. A zero-height tab
    // puts its top near the middle of the view and its button bars below it.
    // BSML's vertical/horizontal tags and buttons add ContentSizeFitters by
    // default; fixed size-delta/pref-size values alone do not stop those fitters
    // from resizing the controls when the tab opens or a button is hovered.
    // BSML starts a modifier-container 3 units up, too close to the tab buttons.
    // A toggle placed this way hangs from its top edge, so half its height centers it.
    // Each filter list is centered under its title; SettingsHost moves the
    // list's scrollbar onto the window's right edge, clear of the list.
    // The other windows are columns of rows with a background. Their height comes from the rows'
    // size-delta-y, so a button or a nested group in one needs it set to be counted.
    // A modifier-container doesn't size its children, so a plain <text> in
    // one needs size-delta-y; otherwise it keeps TMP's default 50-unit height.
    inline constexpr std::string_view SettingsBsml = R"BSML(
<vertical child-control-height='false'>
  <tab-selector tab-tag='tabs'/>

  <tab tags='tabs' tab-name='Connections'>
    <vertical horizontal-fit='PreferredSize' vertical-fit='PreferredSize' spacing='3'>
      <horizontal bg='round-rect-panel' pad='1' pad-left='3' pad-right='2' spacing='3'>
        <image id='twitchIcon' pref-width='10' pref-height='10'/>
        <vertical child-control-height='false' spacing='0'>
          <string-setting text='Twitch Channel' value='twitchChannel' apply-on-change='true' click-off-closes='true' hover-hint='Your Twitch channel name (without #)'/>
          <toggle-setting text='Enable Twitch' value='enableTwitch' apply-on-change='true'/>
        </vertical>
      </horizontal>
      <horizontal bg='round-rect-panel' pad='1' pad-left='3' pad-right='2' spacing='3'>
        <image id='youTubeIcon' pref-width='10' pref-height='10'/>
        <vertical child-control-height='false' spacing='0'>
          <string-setting text='YouTube Channel' value='youTubeChannel' apply-on-change='true' click-off-closes='true' hover-hint='Your @handle, channel id (UC...) or an 11-character video id'/>
          <toggle-setting text='Enable YouTube' value='enableYouTube' apply-on-change='true'/>
        </vertical>
      </horizontal>
      <horizontal bg='round-rect-panel' pad='1' pad-left='3' pad-right='2' spacing='3'>
        <image id='kickIcon' pref-width='10' pref-height='10'/>
        <vertical child-control-height='false' spacing='0'>
          <string-setting text='Kick Channel' value='kickChannel' apply-on-change='true' click-off-closes='true' hover-hint='Your Kick channel slug, profile URL, or numeric chatroom id'/>
          <toggle-setting text='Enable Kick' value='enableKick' apply-on-change='true'/>
        </vertical>
      </horizontal>
    </vertical>
  </tab>

  <tab tags='tabs' tab-name='Appearance'>
    <vertical bg='round-rect-panel' pad='3' horizontal-fit='PreferredSize' vertical-fit='PreferredSize' spacing='3'>
      <button text='Panel' on-click='openPanel' pref-width='60' pref-height='11' hover-hint='Panel size, curve, corners, color, texture, opacity and text size.'/>
      <button text='Positions' on-click='openPositions' pref-width='60' pref-height='11' hover-hint='Where the chat panel sits in the menus and during songs.'/>
    </vertical>
  </tab>

  <tab tags='tabs' tab-name='Requests'>
    <horizontal horizontal-fit='PreferredSize' spacing='3' child-align='UpperCenter'>
      <vertical spacing='3'>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <text text='Queue' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
          <toggle-setting text='Enable Requests' pref-width='64' value='enableSongRequests' apply-on-change='true' hover-hint='Allow chat to add BeatSaver map requests with !bsr followed by the map key. Viewers take back their latest one with !wrongsong or !oops.'/>
          <list-setting text='Who Can Request' pref-width='64' value='whoCanRequest' options='whoCanRequestOptions' apply-on-change='true' hover-hint='Everyone, only mods (and you), or only you.'/>
          <toggle-setting text='Allow Duplicates' pref-width='64' value='allowDuplicates' apply-on-change='true' hover-hint='Allow the same map key to appear more than once in the queue.'/>
          <toggle-setting text='Persist Queue' pref-width='64' value='persistRequestQueue' apply-on-change='true' hover-hint='Restore queued requests after restarting the game.'/>
          <slider-setting text='Max Queue Size' pref-width='64' value='maxQueueSize' min='5' max='100' increment='5' integer-only='true' apply-on-change='true' hover-hint='Viewers cannot add requests once the queue is this long. Mods and broadcaster are exempt.'/>
        </vertical>
      </vertical>
      <vertical spacing='3'>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <text text='Viewers' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
          <slider-setting text='Cooldown' pref-width='64' value='requestCooldown' min='0' max='600' increment='5' integer-only='true' apply-on-change='true' hover-hint='Per-viewer cooldown in seconds. Mods and broadcaster are exempt.'/>
          <slider-setting text='Max Per Viewer' pref-width='64' value='maxPerViewer' min='0' max='10' increment='1' integer-only='true' apply-on-change='true' hover-hint='Requests one viewer may have in the queue at once. 0 = no limit. Mods and broadcaster are exempt.'/>
        </vertical>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <text text='Maps' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
          <slider-setting text='Min Rating' pref-width='64' value='minRating' min='0' max='100' increment='5' integer-only='true' apply-on-change='true' hover-hint='Lowest BeatSaver rating in percent a viewer request may have. 0 = off. Mods and broadcaster are exempt.'/>
          <slider-setting text='Max Length' pref-width='64' value='maxLength' min='0' max='20' increment='1' integer-only='true' apply-on-change='true' hover-hint='Longest song in minutes a viewer may request. 0 = off. Mods and broadcaster are exempt.'/>
          <slider-setting text='Max NPS' pref-width='64' value='maxNps' min='0' max='20' increment='0.5' apply-on-change='true' hover-hint='Notes per second a viewer request may need, on its easiest difficulty. 0 = off. Mods and broadcaster are exempt.'/>
        </vertical>
      </vertical>
    </horizontal>
  </tab>

  <tab tags='tabs' tab-name='Filters' size-delta-y='65'>
    <bg bg='round-rect-panel' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='1' anchor-max-y='1' anchor-pos-x='-33.5' anchor-pos-y='-20' size-delta-x='64' size-delta-y='40'>
      <text text='Users' font-size='4' align='Center' word-wrapping='false' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='15.5' size-delta-x='60' size-delta-y='5'/>
      <list id='userFilterList' select-cell='userSelected' list-style='Simple' visible-cells='5' cell-size='6' list-width='46' show-scrollbar='true' expand-cell='true' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='-3' size-delta-x='46' size-delta-y='30'/>
    </bg>
    <bg bg='round-rect-panel' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='1' anchor-max-y='1' anchor-pos-x='-33.5' anchor-pos-y='-48' size-delta-x='64' size-delta-y='10'>
      <button text='Add' on-click='addUser' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='-22' anchor-pos-y='0' size-delta-x='18' size-delta-y='8' hover-hint='Type a name to add to the list.'/>
      <button id='userModeButton' text='Blocklist' on-click='toggleUserMode' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='0' size-delta-x='24' size-delta-y='8' hover-hint='Blocklist: hide these users, and ignore their requests. Allowlist: show only these users (an empty Allowlist shows everyone; requests still work).'/>
      <button text='Remove' on-click='removeUser' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='22' anchor-pos-y='0' size-delta-x='18' size-delta-y='8' hover-hint='Remove the picked name, or all of them.'/>
    </bg>
    <bg bg='round-rect-panel' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='1' anchor-max-y='1' anchor-pos-x='33.5' anchor-pos-y='-20' size-delta-x='64' size-delta-y='40'>
      <text text='Words' font-size='4' align='Center' word-wrapping='false' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='15.5' size-delta-x='60' size-delta-y='5'/>
      <list id='wordFilterList' select-cell='wordSelected' list-style='Simple' visible-cells='5' cell-size='6' list-width='46' show-scrollbar='true' expand-cell='true' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='-3' size-delta-x='46' size-delta-y='30'/>
    </bg>
    <bg bg='round-rect-panel' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='1' anchor-max-y='1' anchor-pos-x='33.5' anchor-pos-y='-48' size-delta-x='64' size-delta-y='10'>
      <button text='Add' on-click='addWord' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='-22' anchor-pos-y='0' size-delta-x='18' size-delta-y='8' hover-hint='Type a word or phrase to add to the list. Whole words only, any case.'/>
      <button id='wordModeButton' text='Blocklist' on-click='toggleWordMode' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='0' anchor-pos-y='0' size-delta-x='24' size-delta-y='8' hover-hint='Blocklist: hide messages with these words, and ignore their requests. Allowlist: show only messages with one of them (an empty Allowlist shows everything; requests still work).'/>
      <button text='Remove' on-click='removeWord' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='22' anchor-pos-y='0' size-delta-x='18' size-delta-y='8' hover-hint='Remove the picked word, or all of them.'/>
    </bg>
    <bg bg='round-rect-panel' horizontal-fit='Unconstrained' vertical-fit='Unconstrained' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='1' anchor-max-y='1' anchor-pos-x='0' anchor-pos-y='-60.5' size-delta-x='131' size-delta-y='9'>
      <toggle-setting text='Hide Commands' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='-33.5' anchor-pos-y='3.5' size-delta-x='60' size-delta-y='7' value='hideCommands' apply-on-change='true' hover-hint='Keep messages that start with ! out of the chat. !bsr, !wrongsong and !tts still work.'/>
      <toggle-setting text='Hide Filtered Words' anchor-min-x='0.5' anchor-max-x='0.5' anchor-min-y='0.5' anchor-max-y='0.5' anchor-pos-x='33.5' anchor-pos-y='3.5' size-delta-x='60' size-delta-y='7' value='hideFilteredWords' apply-on-change='true' hover-hint='Show the word list above as ******, so viewers cannot read it while you stream. The words still work.'/>
    </bg>
    <modal-keyboard id='filterKeyboard' clear-on-open='true' click-off-closes='true'/>
    <modal id='removeModal' click-off-closes='true' move-to-center='true' size-delta-x='60' size-delta-y='42'>
      <vertical pad='3' spacing='1' child-control-height='false' child-align='MiddleCenter'>
        <text id='removeText' text='Remove?' font-size='3.4' align='Center' word-wrapping='true' rich-text='false' pref-width='54' size-delta-y='10'/>
        <button id='removeSelectedButton' text='Remove' on-click='removeSelected' pref-width='40' pref-height='7'/>
        <button text='Remove All' on-click='removeAll' pref-width='40' pref-height='7'/>
        <button text='Cancel' on-click='cancelRemove' pref-width='40' pref-height='7'/>
      </vertical>
    </modal>
  </tab>

  <tab tags='tabs' tab-name='TTS'>
    <horizontal id='ttsControls' horizontal-fit='PreferredSize' spacing='3' child-align='UpperCenter'>
      <vertical spacing='3'>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <toggle-setting text='Enable TTS' pref-width='64' value='enableTts' apply-on-change='true' hover-hint='Read chat aloud.'/>
          <toggle-setting text='Enable Transport Control Bar' pref-width='64' value='ttsShowBar' apply-on-change='true' hover-hint='Show the floating bar with play/pause, mute, skip and quick settings. Hiding it ends a pause or mute.'/>
          <horizontal vertical-fit='Unconstrained' size-delta-y='7' spacing='2'>
            <button text='Test Speech' on-click='testSpeech' pref-width='31' pref-height='7' hover-hint='Speak a sample line with these settings. Needs TTS on.'/>
            <button text='Reset Bar' on-click='resetSpeechBar' pref-width='31' pref-height='7' hover-hint='Move the transport control bar back to its default place.'/>
          </horizontal>
        </vertical>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <text text='Messages' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
          <toggle-setting text='Say Names' pref-width='64' value='ttsSpeakName' apply-on-change='true' hover-hint='Start each message with who sent it.'/>
          <toggle-setting text='Say Platform' pref-width='64' value='ttsSpeakPlatform' apply-on-change='true' hover-hint='Add which platform it came from, after the name.'/>
          <toggle-setting text='Only !tts Messages' pref-width='64' value='ttsPrefixOnly' apply-on-change='true' hover-hint='Only read messages that start with !tts.'/>
          <slider-setting text='Max Length' pref-width='64' value='ttsMaxChars' min='40' max='160' increment='10' integer-only='true' apply-on-change='true' hover-hint='Longer messages are cut at a word boundary.'/>
        </vertical>
      </vertical>
      <vertical spacing='3'>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <slider-setting text='Volume' pref-width='64' value='ttsVolume' min='0' max='1' increment='0.05' apply-on-change='true' hover-hint='Speech loudness, within the volume set in the game. 1 = full.'/>
          <slider-setting text='Speed' pref-width='64' value='ttsRate' min='0.5' max='2' increment='0.05' apply-on-change='true' hover-hint='Speaking rate. 1 = normal.'/>
          <slider-setting text='Duck Game Audio' pref-width='64' value='ttsDuckMusic' min='0' max='100' increment='5' integer-only='true' apply-on-change='true' hover-hint='How much quieter the music and note sounds get while chat is read, in percent. 0 = off, 100 = silent.'/>
        </vertical>
        <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
          <text text='When To Read' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
          <toggle-setting text='Pause With Game' pref-width='64' value='ttsPauseWithGame' apply-on-change='true' hover-hint='Hold speech while the game is paused. Off = keep reading in the pause menu.'/>
          <toggle-setting text='Between Songs Only' pref-width='64' value='ttsBetweenSongsOnly' apply-on-change='true' hover-hint='Start new messages only outside songs.'/>
          <toggle-setting text='Protective Mode' pref-width='64' value='ttsProtectiveMode' apply-on-change='true' hover-hint='Hold speech while the game is dropping frames.'/>
          <slider-setting text='User Cooldown' pref-width='64' value='ttsCooldown' min='0' max='60' increment='1' integer-only='true' apply-on-change='true' hover-hint='Seconds before the same viewer is read again.'/>
        </vertical>
      </vertical>
    </horizontal>
  </tab>

  <tab tags='tabs' tab-name='General'>
    <modifier-container bg='round-rect-panel' child-expand-width='true' horizontal-fit='PreferredSize' pad-top='2' anchor-pos-y='0'>
      <toggle-setting text='Show Chat Window' value='showWindow' apply-on-change='true' hover-hint='Master switch for the floating chat panel'/>
      <toggle-setting text='Highlight Messages' value='highlightMessages' apply-on-change='true' hover-hint='Dark backdrop behind each message for readability'/>
      <toggle-setting text='Platform Icons' value='platformIcons' apply-on-change='true' hover-hint='Platform and user badge images in front of messages. Off = just name and message.'/>
      <toggle-setting text='Emoji Images' value='emojiImages' apply-on-change='true' hover-hint='Show stream emotes as inline images. Off = plain text names.'/>
      <toggle-setting text='Animated Emotes' value='animatedEmotes' apply-on-change='true' hover-hint='Optional GIF playback. Default off to conserve memory. Limited to 4 animations, 2 MiB of frame data, and 10 updates per second.'/>
      <toggle-setting text='Show Viewer Counts' value='showViewerCounts' apply-on-change='true' hover-hint='Live viewer numbers per platform at the top of the panel'/>
      <toggle-setting text='Show System Messages' value='showSystem' apply-on-change='true' hover-hint='Connection status lines in the chat feed'/>
      <button text='Recenter Window' on-click='recenterWindow' pref-width='46' pref-height='8' size-delta-y='8' hover-hint='Move the chat panel back to its default position.'/>
      <text text='v)BSML" VERSION R"BSML(' font-size='3' align='Center' font-color='#999999' word-wrapping='false' size-delta-y='4'/>
    </modifier-container>
  </tab>
</vertical>
)BSML";

    // The Panel page, from the Appearance tab.
    inline constexpr std::string_view PanelBsml = R"BSML(
<horizontal horizontal-fit='PreferredSize' spacing='3' pad-top='2' child-align='UpperCenter'>
  <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
    <slider-setting text='Curve' pref-width='64' value='curveAmount' min='0' max='10' increment='0.5' apply-on-change='true' hover-hint='Window curve. 0 = flat, higher = stronger curve.'/>
    <slider-setting text='Corners' pref-width='64' value='cornerRadius' min='0' max='10' increment='0.5' apply-on-change='true' hover-hint='Window corner rounding. 0 = square corners.'/>
    <slider-setting text='Width' pref-width='64' value='panelWidth' min='70' max='300' increment='5' apply-on-change='true' hover-hint='Chat window width.'/>
    <slider-setting text='Height' pref-width='64' value='panelHeight' min='30' max='200' increment='5' apply-on-change='true' hover-hint='Chat window height.'/>
    <color-setting text='Color' pref-width='64' value='backgroundColor' apply-on-change='true' hover-hint='Window backdrop color.'/>
  </vertical>
  <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='0'>
    <slider-setting text='Font' pref-width='64' value='fontSize' min='2' max='6' increment='0.2' apply-on-change='true' hover-hint='Chat text size.'/>
    <slider-setting text='Counter' pref-width='64' value='viewerCountSize' min='1.5' max='6' increment='0.1' apply-on-change='true' hover-hint='Size of the viewer-count numbers and platform icons at the top of the chat panel.'/>
    <slider-setting text='Opacity' pref-width='64' value='backgroundOpacity' min='0' max='1' increment='0.05' apply-on-change='true' hover-hint='Window backdrop transparency. 0 = invisible backdrop, text stays.'/>
    <slider-setting text='Highlight' pref-width='64' value='highlightOpacity' min='0.1' max='1' increment='0.05' apply-on-change='true' hover-hint='Darkness of the backdrop behind each message (with Highlight Messages on).'/>
    <button text='Reset Default Appearance' on-click='resetAppearance' pref-width='64' pref-height='8' size-delta-y='8' hover-hint='Restore panel defaults and clear the texture. The panel position is kept.'/>
  </vertical>
</horizontal>
)BSML";

    // The quick settings above the speech control bar: the TTS tab's rows most likely to be
    // changed on the go, with the same ranges. ControlBar sizes its screen for six rows. No
    // hover hints: the game shows those on its own menu screens.
    inline constexpr std::string_view QuickSpeechBsml = R"BSML(
<vertical id='ttsControls' child-control-height='false' child-align='MiddleCenter' spacing='0'>
  <slider-setting text='Volume' pref-width='72' size-delta-y='7' value='ttsVolume' min='0' max='1' increment='0.05' apply-on-change='true'/>
  <slider-setting text='Speed' pref-width='72' size-delta-y='7' value='ttsRate' min='0.5' max='2' increment='0.05' apply-on-change='true'/>
  <slider-setting text='Duck Game Audio' pref-width='72' size-delta-y='7' value='ttsDuckMusic' min='0' max='100' increment='5' integer-only='true' apply-on-change='true'/>
  <toggle-setting text='Say Names' pref-width='72' size-delta-y='7' value='ttsSpeakName' apply-on-change='true'/>
  <toggle-setting text='Only !tts Messages' pref-width='72' size-delta-y='7' value='ttsPrefixOnly' apply-on-change='true'/>
  <toggle-setting text='Between Songs Only' pref-width='72' size-delta-y='7' value='ttsBetweenSongsOnly' apply-on-change='true'/>
</vertical>
)BSML";

    // The Voice window beside the TTS tab. Binds to VoiceHost; the list is filled in code.
    // The window takes the width of its longest unwrapped line, so the footnote stays one
    // short line, like the Panel Texture window's.
    inline constexpr std::string_view VoiceBsml = R"BSML(
<vertical bg='round-rect-panel' pad='3' spacing='1' child-control-height='false' child-align='UpperCenter' horizontal-fit='PreferredSize' vertical-fit='PreferredSize'>
  <text text='Voice' font-size='5' align='Center' word-wrapping='false' pref-width='74' size-delta-y='6'/>
  <list id='voiceList' select-cell='voiceSelected' list-style='List' visible-cells='3' cell-size='8.5' list-width='74' expand-cell='true'/>
  <text text='Picking a voice plays a sample. Heavy voices can stutter a busy game.' font-size='2.6' font-color='#AAAAAA' align='Center' word-wrapping='true' pref-width='74' size-delta-y='7'/>
</vertical>
)BSML";

    // The Panel Texture window beside Appearance > Panel. Values bind to
    // TextureHost; the list is filled in code. It is taller than the screen, so
    // it stands on the screen's bottom edge: centred, it reached into the floor.
    inline constexpr std::string_view TextureBsml = R"BSML(
<vertical bg='round-rect-panel' pad='3' spacing='0' child-control-height='false' child-align='UpperCenter' horizontal-fit='PreferredSize' vertical-fit='PreferredSize' anchor-min-y='0' anchor-max-y='0' pivot-y='0' anchor-pos-y='2'>
  <text text='Panel Texture' font-size='5' align='Center' word-wrapping='false' pref-width='74' size-delta-y='6'/>
  <list id='textureList' select-cell='textureSelected' list-style='List' visible-cells='4' cell-size='8.5' list-width='74' expand-cell='true'/>
  <list-setting text='Fit' pref-width='74' value='textureFit' options='fitOptions' apply-on-change='true' hover-hint='Tile repeats the texture at Size. Stretch covers the panel with one copy. Frame keeps the corners at a third of Size and stretches the rest.'/>
  <slider-setting text='Size' pref-width='74' value='textureSize' min='10' max='200' increment='5' apply-on-change='true' hover-hint='How wide one copy of the texture draws, for Tile and Frame.'/>
  <slider-setting text='Strength' pref-width='74' value='textureOpacity' min='0' max='3' increment='0.05' apply-on-change='true' hover-hint='0 hides the texture. 1 keeps its original opacity. Higher values strengthen translucent details.'/>
  <button text='Refresh List' on-click='refreshTextures' pref-width='34' pref-height='8' hover-hint='Reload up to 64 PNGs, at most 2048 × 2048 and 16 MiB each.'/>
  <text text='Add PNGs to /sdcard/ModData/com.beatgames.beatsaber/Mods/)BSML" MOD_ID R"BSML(/Textures' font-size='2.6' font-color='#AAAAAA' align='Center' word-wrapping='true' pref-width='74' size-delta-y='7'/>
</vertical>
)BSML";

    // The Positions page, from the Appearance tab. A column as wide as the
    // others: a long wrapped text would make the page as wide as its one line.
    inline constexpr std::string_view PositionsBsml = R"BSML(
<horizontal horizontal-fit='PreferredSize' pad-top='2' child-align='UpperCenter'>
  <vertical spacing='3'>
    <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='1'>
      <text text='Menus' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
      <button text='Capture Menu Position' on-click='captureMenuPosition' pref-width='64' pref-height='8' size-delta-y='8' hover-hint='Save where the panel is now as its place in the menus.'/>
      <text text='Songs' font-size='4' align='Center' word-wrapping='false' pref-width='64' size-delta-y='5'/>
      <button text='Capture Playing Position' on-click='capturePlayingPosition' pref-width='64' pref-height='8' size-delta-y='8' hover-hint='Save where the panel is now as its place during songs, and turn Separate Playing Position on.'/>
    </vertical>
    <vertical bg='round-rect-panel' pad='1' pad-left='2' pad-right='2' child-control-height='false' spacing='1'>
      <button text='Clear Positions' on-click='clearPositions' pref-width='64' pref-height='8' size-delta-y='8' hover-hint='Reset the saved menu and song positions, and turn Separate Playing Position off.'/>
      <toggle-setting text='Separate Playing Position' pref-width='64' value='separatePlayingPosition' apply-on-change='true' hover-hint='During songs, move the panel to the captured playing position. Off = it stays at the menu position. Dragging it in the pause menu saves the playing position.'/>
    </vertical>
  </vertical>
</horizontal>
)BSML";
}
