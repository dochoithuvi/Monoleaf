"""What Monoleaf does not have must not come back into the firmware unseen.

The linker leaves out whatever nothing calls, so one forgotten call brings back the assistant, the online read-aloud,
the factory tests or the Opus library (about 200 KB) without any visible change. This reads the overlay as the
minimal build does and looks for such calls; it also runs the choice of key functions with the removed ones hidden.
"""
import pathlib
import re
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
MAIN = ROOT / 'overlay/main'


def minimal(text):
    """The lines left when METALIO_MINIMAL_UI is 1; other conditions keep both branches."""
    out, stack = [], []
    for line in text.splitlines():
        m = re.match(r'\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b\s*(.*?)\s*(//.*)?$', line)
        if not m:
            if all(stack):
                out.append(re.sub(r'//.*', '', line))
        elif m[1] in ('if', 'ifdef', 'ifndef'):
            stack.append({'METALIO_MINIMAL_UI': True, '!METALIO_MINIMAL_UI': None}.get(m[2], 1) if m[1] == 'if' else 1)
        elif m[1] == 'endif':
            stack.pop()
        elif stack[-1] is True:
            stack[-1] = False
        elif stack[-1] is None:
            stack[-1] = True
    assert not stack
    return '\n'.join(out)


assert minimal('#if METALIO_MINIMAL_UI\na\n#else\nb\n#endif\n#if !METALIO_MINIMAL_UI // x\nc\n#endif\nd') == 'a\nd'

ROOTS = (r'\bConversationController::GetInstance', r'\bAgingTest(Poll|LoadBootState|Start|Stop)\(', r'\bBookAudiobook\w+\(',
         r'\bAudiobook(Session|Prefs|Preview)\w*\(', r'\bSettingsTest\w+', r'\bSettingsLogUpload_(Start|Teardown)\(',
         r'\bSettingsConversationTab_\w+', r'\bopus_\w+\(', r'\bAppAudioOggReader\b', r'\bDvpCamera\w*\b(?!\.h)',
         r'AudioRuntime::GetInstance\(\)\.(Service|Acquire|Release|RequestRelease|EnsureStarted|Configure|StopIfUnused|RetryPendingReleases)\(',
         r'\bInitializeDeviceMcpTools\(', r'\bassistant_chat_store_init\(')
STUBS = {'BookAudiobookVoicePickerOpen', 'BookAudiobookCloseVoicePicker', 'BookAudiobookCustomTimerPickerOpen',
         'BookAudiobookCloseCustomTimerPicker'}  # empty answers for the stock header, defined in the settings sheet
found = []
for path in sorted(MAIN.rglob('*')):
    rel = path.relative_to(MAIN).as_posix()
    # The assistant page itself is only reached from outside; monoleaf_audio is the MP3 library.
    if path.suffix not in ('.cc', '.h') or rel.startswith(('ui/apps/assistant/', 'business/conversation/')):
        continue
    text = path.read_text(encoding='utf-8')
    if 'METALIO_MINIMAL_UI' in text and rel != 'infra/monoleaf_config.h' and not re.search(r'#include "(infra/monoleaf_config|ui/home/home_minimal|audio_runtime)\.h"', text):
        found.append(rel + ': uses the switch without including it, so the stock branch would be built')
    body = '\n'.join(l for l in minimal(text).splitlines() if not l.lstrip().startswith('#include'))
    for root in ROOTS:
        for m in re.finditer(root, body):
            if m[0].rstrip('(') not in STUBS:
                found.append(f'{rel}: {m[0]}')
assert not found, '\n'.join(found)

presentation = minimal((MAIN / 'business/conversation/conversation_presentation.h').read_text(encoding='utf-8'))
assert 'static constexpr bool IsActive() {' in presentation and 'static void RequestOpen() {}' in presentation
runtime = minimal((MAIN / 'sysmgmt/audio/audio_runtime.h').read_text(encoding='utf-8'))
assert 'AudioService service_;' not in runtime
player = minimal((MAIN / 'business/app_store/app_audio_player.cc').read_text(encoding='utf-8'))
assert 'kAudioFormats = XZ_APP_AUDIO_WAV_PCM | XZ_APP_AUDIO_MP3;' in player and 'AppAudioRunAudiobook(*player' in player
log_page = minimal((MAIN / 'ui/apps/settings/settings_log_tab.cc').read_text(encoding='utf-8'))
assert 'LangString_SETTINGS_LOG_UPLOAD' not in log_page and 'LangString_SETTINGS_LOG_CLEAR,' in log_page

# The functions of a key: the removed ones are not shown, a saved file holding them stays valid, a new choice drops them.
keys = (MAIN / 'ui/apps/settings/settings_keys.cc').read_text(encoding='utf-8')
bindings = (MAIN / 'infra/storage/key_bindings.cc').read_text(encoding='utf-8')
offered = keys[keys.index('#if METALIO_MINIMAL_UI\n// Monoleaf has no assistant'):keys.index('static constexpr BindingKey kKeyOrder')]
def function(name):
    begin = re.search(r'^\S.*\b' + name + r'\(.*\{$', bindings, re.M).start()
    return bindings[begin:bindings.index('\n}\n', begin) + 3]
source = '''#include <cassert>
#include <cstdint>
#include <initializer_list>
#define METALIO_MINIMAL_UI 1
#define BOARD_HAS_FRONTLIGHT 1
// As in the stock infra/storage/key_bindings.h.
enum class BindingKey : uint8_t { Boot, Power, VolumeUp, VolumeDown, Previous, Next, Home, Count };
enum class BindingAction : uint8_t { None, FullRefresh, Back, Home, VolumeUp, VolumeDown, VolumeMax, VolumeMin, LightUp,
    LightDown, Standby, Wake, Mute, Light, OpenAi, Record, ReaderSettings, Interrupt, Previous, Next, Shutdown, RejectCall, Count };
using BindingMask = uint32_t;
constexpr BindingMask BindingBit(BindingAction a) { return a == BindingAction::None ? 0 : BindingMask{1} << unsigned(a); }
constexpr BindingMask kBindingLocalActions = BindingBit(BindingAction::OpenAi) | BindingBit(BindingAction::Record) |
    BindingBit(BindingAction::ReaderSettings) | BindingBit(BindingAction::Interrupt) | BindingBit(BindingAction::Previous) |
    BindingBit(BindingAction::Next) | BindingBit(BindingAction::RejectCall);
static constexpr unsigned kKeyCount = unsigned(BindingKey::Count), kActionCount = unsigned(BindingAction::Count);
static constexpr BindingMask Bit(BindingAction a) { return BindingBit(a); }
''' + function('KeyBindingsActionSupported') + function('ConflictingActions') + function('ValidateBinding') + \
    function('KeyBindingsCandidate') + offered + r'''
int main() {
    using A = BindingAction;
    for (A a : {A::OpenAi, A::Record, A::Interrupt}) assert(!Offered(a) && KeyBindingsActionSupported(a));
    for (A a : {A::None, A::Home, A::Light, A::ReaderSettings, A::Previous, A::Next, A::Shutdown}) assert(Offered(a));
    assert(!Offered(A::RejectCall));
    // What the stock defaults and an older saved file hold is still accepted as it is.
    const BindingMask boot = Bit(A::ReaderSettings) | Bit(A::Interrupt), hold = Bit(A::OpenAi) | Bit(A::Record);
    assert(ValidateBinding(BindingKey::Boot, false, boot) && ValidateBinding(BindingKey::Boot, true, hold));
    const auto choose = [](BindingMask now, A a) { return KeyBindingsCandidate(now, a) & ~kNotOffered; };
    assert(choose(boot, A::ReaderSettings) == 0);  // switched off: nothing unseen stays behind
    assert(choose(boot, A::Home) == (Bit(A::ReaderSettings) | Bit(A::Home)));
    assert(choose(hold, A::Light) == Bit(A::Light) && choose(hold, A::Next) == Bit(A::Next) && choose(hold, A::None) == 0);
    for (unsigned a = 0; a < kActionCount; ++a)
        if (Offered(A(a))) assert((choose(boot, A(a)) & kNotOffered) == 0 && (choose(hold, A(a)) & kNotOffered) == 0);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    code, exe = pathlib.Path(tmp) / 'keys.cc', pathlib.Path(tmp) / 'keys'
    code.write_text(source, encoding='utf-8')
    subprocess.run(['c++', '-std=c++20', '-O1', '-Wall', '-Werror', '-fsanitize=undefined', str(code), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
shown = keys[keys.index('static void BuildEditor() {'):]
assert shown.count('!Offered(action.action)') == 2  # the buttons and the help text
print('trimmed features ok')
