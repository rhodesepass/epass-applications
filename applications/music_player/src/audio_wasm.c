#include "audio.h"

#include <emscripten.h>
#include <stdlib.h>

struct music_audio {
    int id;
};

EM_JS(int, browser_open, (const char *path_ptr, int volume_percent), {
    let bytes, context;
    try {
        bytes = FS.readFile(UTF8ToString(path_ptr));
        context = new (window.AudioContext || window.webkitAudioContext)();
    } catch (_) { return 0; }
    const id = Module.musicNextId = (Module.musicNextId || 0) + 1;
    const entries = Module.musicPlayers || (Module.musicPlayers = new Map());
    const entry = {context: context, gain: context.createGain(), offset: 0, wantPlay: true};
    entry.setVolume = function(percent) {
        entry.gain.gain.value = Math.max(0, Math.min(100, percent)) / 100;
    };
    entry.setVolume(volume_percent);
    entry.gain.connect(context.destination);
    entries.set(id, entry);
    entry.position = function() {
        if (!entry.source) return entry.offset;
        return Math.min(entry.buffer.duration, entry.offset + context.currentTime - entry.started);
    };
    entry.stop = function() {
        if (!entry.source) return;
        entry.offset = entry.position();
        entry.source.onended = null;
        entry.source.stop();
        entry.source.disconnect();
        entry.source = null;
    };
    entry.start = function() {
        if (!entry.wantPlay || !entry.buffer || entry.source) return;
        if (entry.offset >= entry.buffer.duration) {
            entry.offset = entry.buffer.duration;
            entry.ended = true;
            return;
        }
        const source = context.createBufferSource();
        source.buffer = entry.buffer;
        source.connect(entry.gain);
        source.onended = function() {
            source.disconnect();
            entry.source = null;
            entry.offset = entry.buffer.duration;
            entry.ended = true;
        };
        entry.started = context.currentTime;
        entry.source = source;
        source.start(0, entry.offset);
    };
    entry.removeButton = function() {
        if (entry.button) entry.button.remove();
        entry.button = null;
    };
    entry.play = function() {
        entry.wantPlay = true;
        if (entry.ended) { entry.ended = false; entry.offset = 0; }
        context.resume().catch(function() { if (entries.has(id)) entry.failed = true; });
        entry.start();
        if (context.state !== 'running' && !entry.button) {
            // Some browsers require resume() directly inside a trusted click.
            entry.button = document.createElement('button');
            entry.button.textContent = '点此开始播放音乐';
            entry.button.style.cssText = 'position:fixed;bottom:1rem;right:1rem;z-index:1000;padding:.7em 1em';
            entry.button.onclick = entry.play;
            document.body.appendChild(entry.button);
        }
    };
    context.onstatechange = function() {
        if (context.state === 'running') entry.removeButton();
    };
    entry.play();
    context.decodeAudioData(bytes.buffer).then(function(buffer) {
        if (!entries.has(id)) return;
        entry.buffer = buffer;
        entry.offset = Math.min(entry.offset, buffer.duration);
        entry.start();
    }).catch(function() {
        entry.failed = true;
        entry.removeButton();
    });
    return id;
});

EM_JS(void, browser_close, (int id), {
    const entries = Module.musicPlayers;
    const e = entries.get(id);
    entries.delete(id);
    e.removeButton();
    e.stop();
    e.gain.disconnect();
    e.buffer = null;
    e.context.onstatechange = null;
    e.context.close();
});

EM_JS(void, browser_pause, (int id, int paused), {
    const e = Module.musicPlayers.get(id);
    if (paused) {
        e.wantPlay = false;
        e.removeButton();
        e.stop();
    } else {
        e.play();
    }
});

EM_JS(void, browser_set_volume, (int id, int percent), {
    Module.musicPlayers.get(id).setVolume(percent);
});

EM_JS(int, music_volume_load, (void), {
    try {
        const raw = localStorage.getItem('epass.music_player.volume');
        const value = Number(raw);
        if (raw !== null && raw.trim().length && Number.isInteger(value) && value >= 0 && value <= 100)
            return value;
    } catch (_) {}
    return 100;
});

EM_JS(void, music_volume_save, (int volume_percent), {
    try {
        localStorage.setItem('epass.music_player.volume', String(Math.max(0, Math.min(100, volume_percent))));
    } catch (_) {}
});

EM_JS(void, browser_seek, (int id, double position), {
    const e = Module.musicPlayers.get(id);
    position = Math.max(0, position / 1000);
    e.stop();
    if (e.ended) e.wantPlay = false;
    e.ended = false;
    e.offset = e.buffer ? Math.min(position, e.buffer.duration) : position;
    e.start();
});

EM_JS(int, browser_info, (int id, double *clocks), {
    const e = Module.musicPlayers.get(id);
    HEAPF64[clocks >> 3] = e.position() * 1000;
    HEAPF64[(clocks >> 3) + 1] = e.buffer ? e.buffer.duration * 1000 : 0;
    if (e.failed) return 3;
    if (e.ended) return 2;
    return e.wantPlay && e.context.state === 'running' ? 0 : 1;
});

music_audio_t *music_audio_open(const char *path, int volume_percent)
{
    music_audio_t *audio = malloc(sizeof(*audio));
    if (audio) {
        audio->id = browser_open(path, volume_percent);
        if (!audio->id) {
            free(audio);
            return NULL;
        }
    }
    return audio;
}

void music_audio_close(music_audio_t *audio)
{
    if (audio) {
        browser_close(audio->id);
        free(audio);
    }
}

void music_audio_set_volume(music_audio_t *audio, int volume_percent)
{
    if (audio) browser_set_volume(audio->id, volume_percent);
}

void music_audio_pause(music_audio_t *audio, bool paused)
{
    if (audio) browser_pause(audio->id, paused);
}

void music_audio_seek(music_audio_t *audio, int64_t position_ms)
{
    if (audio) browser_seek(audio->id, (double)position_ms);
}

music_audio_info_t music_audio_info(music_audio_t *audio)
{
    music_audio_info_t info = {.state = MUSIC_ERROR};
    if (audio) {
        double clocks[2];
        info.state = (music_audio_state_t)browser_info(audio->id, clocks);
        info.position_ms = (int64_t)clocks[0];
        info.duration_ms = (int64_t)clocks[1];
    }
    return info;
}
