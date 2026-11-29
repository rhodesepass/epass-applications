#include "modplay.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AMIGA_CLOCK 3546895u

/* C-1 .. B-3，finetune 0。别的 finetune 在触发音符时按 2^(-ft/96) 折。 */
static const uint16_t k_periods[36] = {
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
};

static const uint8_t k_sine[32] = {
    0, 24, 49, 74, 97, 120, 141, 161,
    180, 197, 212, 224, 235, 244, 250, 253,
    255, 253, 250, 244, 235, 224, 212, 197,
    180, 161, 141, 120, 97, 74, 49, 24
};

typedef struct {
    const uint8_t *data;
    int length;
    int loop_start;
    int loop_len;
    uint64_t pos;
    int volume;
    int period;
    int porta_target;
    int porta_speed;
    int vibrato_speed;
    int vibrato_depth;
    int vibrato_pos;
    int volslide;
    int offset_mem;
    int finetune;
    int instrument;
    int arp0, arp1;
    int vib_period;
    int delay_tick;
    int delay_period;
    int delay_ins;
} channel_t;

struct mod_player {
    uint8_t *file;
    char title[21];
    int song_len;
    int restart;
    uint8_t order[128];
    const uint8_t *patterns;
    const uint8_t *sample[32];
    int sample_len[32];
    int sample_loop_start[32];
    int sample_loop_len[32];
    int sample_vol[32];
    int sample_ft[32];
    channel_t ch[4];
    int order_pos;
    int row;
    int tick;
    int speed;
    int tempo;
    int samples_left;
    int delay_left;
    int holding;
    int loop_row;
    int loop_count;
    int pending_order;
    int pending_row;
    bool break_row;
};

static int clamp_vol(int v)
{
    if(v < 0) return 0;
    if(v > 64) return 64;
    return v;
}

static int nearest_period_index(int period)
{
    int best = 0;
    int bestd = 1 << 30;
    for(int i = 0; i < 36; i++) {
        int d = k_periods[i] - period;
        if(d < 0) d = -d;
        if(d < bestd) {
            bestd = d;
            best = i;
        }
    }
    return best;
}

/* ft 是 -8..7。用 16.16 的 2^(-ft/96)，避免在混音热路径上拉 libm。 */
static int tune_period(int period, int ft)
{
    /* 下标 0 是 finetune -8，8 是 0。值 = 65536 * 2^(-ft/96)。 */
    static const uint32_t scale[16] = {
        69433, 68933, 68438, 67945, 67456, 66971, 66489, 66011,
        65536, 65065, 64596, 64132, 63670, 63212, 62757, 62306
    };
    int idx = nearest_period_index(period);
    int sidx = ft + 8;
    if(sidx < 0) sidx = 0;
    if(sidx > 15) sidx = 15;
    int tuned = (int)(((uint32_t)k_periods[idx] * scale[sidx] + 32768u) >> 16);
    if(tuned < 113) tuned = 113;
    if(tuned > 856) tuned = 856;
    return tuned;
}

static int period_plus_semitones(int period, int semis)
{
    int idx = nearest_period_index(period) + semis;
    if(idx < 0) idx = 0;
    if(idx > 35) idx = 35;
    return k_periods[idx];
}

static int vibrato_delta(channel_t *ch)
{
    int pos = ch->vibrato_pos & 63;
    int amp = k_sine[pos & 31];
    if(pos & 32) amp = -amp;
    return (amp * ch->vibrato_depth) >> 7;
}

static void trigger(mod_player_t *p, channel_t *ch, int period, int ins, int offset)
{
    if(ins > 0 && ins <= 31) {
        ch->instrument = ins;
        ch->finetune = p->sample_ft[ins];
        ch->volume = p->sample_vol[ins];
        ch->data = p->sample[ins];
        ch->length = p->sample_len[ins];
        ch->loop_start = p->sample_loop_start[ins];
        ch->loop_len = p->sample_loop_len[ins];
    }
    if(period > 0) {
        ch->period = tune_period(period, ch->finetune);
        ch->porta_target = ch->period;
        ch->pos = (uint32_t)offset << 16;
        ch->vibrato_pos = 0;
        ch->vib_period = ch->period;
    }
}

static void porta_to(channel_t *ch)
{
    if(ch->porta_speed <= 0 || ch->porta_target <= 0) return;
    if(ch->period < ch->porta_target) {
        ch->period += ch->porta_speed;
        if(ch->period > ch->porta_target) ch->period = ch->porta_target;
    } else if(ch->period > ch->porta_target) {
        ch->period -= ch->porta_speed;
        if(ch->period < ch->porta_target) ch->period = ch->porta_target;
    }
}

static void vol_slide(channel_t *ch)
{
    int up = (ch->volslide >> 4) & 0x0f;
    int down = ch->volslide & 0x0f;
    if(up) ch->volume = clamp_vol(ch->volume + up);
    else ch->volume = clamp_vol(ch->volume - down);
}

static void effect_tick0(mod_player_t *p, channel_t *ch, int effect, int param,
                         int period, int ins)
{
    switch(effect) {
    case 0x0:
        ch->arp0 = (param >> 4) & 0x0f;
        ch->arp1 = param & 0x0f;
        break;
    case 0x1:
    case 0x2:
        if(param) ch->porta_speed = param;
        break;
    case 0x3:
        if(param) ch->porta_speed = param;
        if(period) ch->porta_target = tune_period(period, ch->finetune);
        if(ins > 0 && ins <= 31) ch->volume = p->sample_vol[ins];
        break;
    case 0x4:
        if(param & 0xf0) ch->vibrato_speed = (param >> 4) & 0x0f;
        if(param & 0x0f) ch->vibrato_depth = param & 0x0f;
        break;
    case 0x5:
        if(period) ch->porta_target = tune_period(period, ch->finetune);
        if(param) ch->volslide = param;
        if(ins > 0 && ins <= 31) ch->volume = p->sample_vol[ins];
        break;
    case 0x6:
        if(param) ch->volslide = param;
        break;
    case 0x9: {
        int off = param ? param : ch->offset_mem;
        ch->offset_mem = off;
        if(ch->pos == 0) {
            int bytes = off << 8;
            if(ch->length > 0 && bytes >= ch->length) bytes = 0;
            ch->pos = (uint32_t)bytes << 16;
        }
        break;
    }
    case 0xA:
        if(param) ch->volslide = param;
        break;
    case 0xB:
        p->pending_order = param;
        if(!p->break_row) p->pending_row = 0;
        p->break_row = true;
        break;
    case 0xC:
        ch->volume = clamp_vol(param > 64 ? 64 : param);
        break;
    case 0xD:
        p->pending_row = ((param >> 4) & 0x0f) * 10 + (param & 0x0f);
        if(p->pending_row > 63) p->pending_row = 63;
        if(p->pending_order < 0) p->pending_order = p->order_pos + 1;
        p->break_row = true;
        break;
    case 0xE:
        switch((param >> 4) & 0x0f) {
        case 0x1:
            ch->period -= param & 0x0f;
            if(ch->period < 113) ch->period = 113;
            break;
        case 0x2:
            ch->period += param & 0x0f;
            if(ch->period > 856) ch->period = 856;
            break;
        case 0x5:
            ch->finetune = (param & 0x0f);
            if(ch->finetune >= 8) ch->finetune -= 16;
            break;
        case 0x6:
            if((param & 0x0f) == 0) {
                p->loop_row = p->row;
            } else if(p->loop_count <= 0) {
                p->loop_count = param & 0x0f;
                p->pending_order = p->order_pos;
                p->pending_row = p->loop_row;
                p->break_row = true;
            } else if(--p->loop_count > 0) {
                p->pending_order = p->order_pos;
                p->pending_row = p->loop_row;
                p->break_row = true;
            }
            break;
        case 0x9:
            break;
        case 0xA:
            ch->volume = clamp_vol(ch->volume + (param & 0x0f));
            break;
        case 0xB:
            ch->volume = clamp_vol(ch->volume - (param & 0x0f));
            break;
        case 0xC:
            break;
        case 0xD:
            break;
        case 0xE:
            p->delay_left = param & 0x0f;
            break;
        default:
            break;
        }
        break;
    case 0xF:
        if(param == 0) break;
        if(param <= 32) p->speed = param;
        else p->tempo = param;
        break;
    default:
        break;
    }
    ch->vib_period = ch->period;
}

static void effect_tick_n(channel_t *ch, int effect, int param, int tick)
{
    switch(effect) {
    case 0x0:
        if(param) {
            int semis = (tick % 3) == 1 ? ch->arp0 : (tick % 3) == 2 ? ch->arp1 : 0;
            ch->vib_period = period_plus_semitones(ch->period, semis);
        }
        break;
    case 0x1:
        ch->period -= ch->porta_speed;
        if(ch->period < 113) ch->period = 113;
        ch->vib_period = ch->period;
        break;
    case 0x2:
        ch->period += ch->porta_speed;
        if(ch->period > 856) ch->period = 856;
        ch->vib_period = ch->period;
        break;
    case 0x3:
        porta_to(ch);
        ch->vib_period = ch->period;
        break;
    case 0x4:
        ch->vibrato_pos = (ch->vibrato_pos + ch->vibrato_speed) & 63;
        ch->vib_period = ch->period + vibrato_delta(ch);
        break;
    case 0x5:
        porta_to(ch);
        vol_slide(ch);
        ch->vib_period = ch->period;
        break;
    case 0x6:
        ch->vibrato_pos = (ch->vibrato_pos + ch->vibrato_speed) & 63;
        ch->vib_period = ch->period + vibrato_delta(ch);
        vol_slide(ch);
        break;
    case 0xA:
        vol_slide(ch);
        break;
        case 0xE:
        if(((param >> 4) & 0x0f) == 0x9) {
            int n = param & 0x0f;
            if(n && (tick % n) == 0) ch->pos = 0;
        } else if(((param >> 4) & 0x0f) == 0xC) {
            if(tick == (param & 0x0f)) ch->volume = 0;
        }
        break;
    default:
        break;
    }
}

static void read_row(mod_player_t *p)
{
    if(p->order_pos < 0 || p->order_pos >= p->song_len) p->order_pos = 0;
    int pat = p->order[p->order_pos];
    const uint8_t *rowp = p->patterns + pat * 1024 + p->row * 16;
    p->break_row = false;
    p->pending_order = -1;
    p->pending_row = 0;

    for(int c = 0; c < 4; c++) {
        const uint8_t *cell = rowp + c * 4;
        int ins = (cell[0] & 0xf0) | (cell[2] >> 4);
        int period = ((cell[0] & 0x0f) << 8) | cell[1];
        int effect = cell[2] & 0x0f;
        int param = cell[3];
        channel_t *ch = &p->ch[c];
        bool toneporta = effect == 0x3 || effect == 0x5;
        bool notedelay = effect == 0xE && ((param >> 4) & 0x0f) == 0xD &&
                         (param & 0x0f) != 0;

        ch->delay_tick = 0;
        if(ins > 0 && ins <= 31) {
            ch->instrument = ins;
            ch->finetune = p->sample_ft[ins];
        }
        if(effect == 0xE && ((param >> 4) & 0x0f) == 0x5) {
            ch->finetune = param & 0x0f;
            if(ch->finetune >= 8) ch->finetune -= 16;
        }
        if(notedelay) {
            ch->delay_tick = param & 0x0f;
            ch->delay_period = period;
            ch->delay_ins = ins;
        } else if(period && !toneporta) {
            trigger(p, ch, period, ins, 0);
        } else if(period && toneporta) {
            ch->porta_target = tune_period(period, ch->finetune);
        }
        if(ins > 0 && ins <= 31 && !toneporta && !notedelay)
            ch->volume = p->sample_vol[ins];

        effect_tick0(p, ch, effect, param, period, ins);
    }
}

static void advance_row(mod_player_t *p)
{
    if(p->break_row) {
        int next = p->pending_order;
        int row = p->pending_row;
        if(next < 0) next = p->order_pos + 1;
        if(next >= p->song_len)
            next = (p->restart >= 0 && p->restart < p->song_len) ? p->restart : 0;
        p->order_pos = next;
        p->row = row;
    } else {
        p->row++;
        if(p->row >= 64) {
            p->row = 0;
            p->order_pos++;
            if(p->order_pos >= p->song_len)
                p->order_pos = (p->restart >= 0 && p->restart < p->song_len) ? p->restart : 0;
        }
    }
    p->break_row = false;
    p->pending_order = -1;
}

static void player_tick(mod_player_t *p)
{
    if(p->tick == 0 && !p->holding)
        read_row(p);
    else if(p->tick != 0 && !p->holding) {
        int pat = p->order[p->order_pos];
        const uint8_t *rowp = p->patterns + pat * 1024 + p->row * 16;
        for(int c = 0; c < 4; c++) {
            channel_t *ch = &p->ch[c];
            if(ch->delay_tick && p->tick == ch->delay_tick && ch->delay_period)
                trigger(p, ch, ch->delay_period, ch->delay_ins, 0);
            const uint8_t *cell = rowp + c * 4;
            effect_tick_n(ch, cell[2] & 0x0f, cell[3], p->tick);
        }
    }

    p->tick++;
    if(p->speed < 1) p->speed = 1;
    if(p->tick >= p->speed) {
        p->tick = 0;
        if(p->delay_left > 0) {
            p->delay_left--;
            p->holding = 1;
        } else {
            p->holding = 0;
            advance_row(p);
        }
    }
}

static int channel_sample(channel_t *ch)
{
    if(!ch->data || ch->length <= 0 || ch->vib_period <= 0)
        return 0;
    int idx = (int)(ch->pos >> 16);
    if(ch->loop_len > 2) {
        int end = ch->loop_start + ch->loop_len;
        if(end > ch->length) end = ch->length;
        if(idx >= end) {
            int span = ch->loop_len;
            if(span < 1) span = 1;
            int rel = idx - ch->loop_start;
            if(rel < 0) rel = 0;
            idx = ch->loop_start + (rel % span);
            ch->pos = ((uint64_t)idx << 16) | (ch->pos & 0xffffu);
        }
    } else if(idx >= ch->length) {
        return 0;
    }
    if(idx < 0 || idx >= ch->length) return 0;
    return (int8_t)ch->data[idx] * ch->volume;
}

static void mix_one(mod_player_t *p, int16_t *dst, int rate)
{
    static const int pan_l[4] = {192, 64, 64, 192};
    static const int pan_r[4] = {64, 192, 192, 64};
    int acc_l = 0, acc_r = 0;

    for(int c = 0; c < 4; c++) {
        channel_t *ch = &p->ch[c];
        int s = channel_sample(ch);
        acc_l += s * pan_l[c];
        acc_r += s * pan_r[c];
        if(ch->data && ch->vib_period > 0 &&
           (ch->pos >> 16) < (uint64_t)ch->length) {
            uint32_t step = (uint32_t)(((uint64_t)AMIGA_CLOCK << 16) /
                                       ((uint64_t)ch->vib_period * (uint64_t)rate));
            ch->pos += step;
        }
    }
    /* 每侧声像权重合计 512，四轨满幅同相时仍保留 18 dB 余量。 */
    dst[0] = (int16_t)(acc_l / 1024);
    dst[1] = (int16_t)(acc_r / 1024);
}

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

mod_player_t *mod_load(const char *path)
{
    FILE *fp;
    long length;
    mod_player_t *p;
    int npat = 0;

    if(!path) return NULL;
    fp = fopen(path, "rb");
    if(!fp) return NULL;
    if(fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    length = ftell(fp);
    if(length < 1084 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    p = calloc(1, sizeof(*p));
    if(!p) {
        fclose(fp);
        return NULL;
    }
    p->file = malloc((size_t)length);
    if(!p->file || fread(p->file, 1, (size_t)length, fp) != (size_t)length) {
        fclose(fp);
        mod_free(p);
        return NULL;
    }
    fclose(fp);

    const uint8_t *magic = p->file + 1080;
    if(memcmp(magic, "M.K.", 4) != 0 && memcmp(magic, "M!K!", 4) != 0 &&
       memcmp(magic, "4CHN", 4) != 0 && memcmp(magic, "FLT4", 4) != 0) {
        mod_free(p);
        return NULL;
    }

    memcpy(p->title, p->file, 20);
    p->title[20] = 0;
    for(int i = 19; i >= 0 && (p->title[i] == ' ' || p->title[i] == 0); i--)
        p->title[i] = 0;

    p->song_len = p->file[950];
    p->restart = p->file[951];
    if(p->song_len < 1 || p->song_len > 128) {
        mod_free(p);
        return NULL;
    }
    if(p->restart >= p->song_len) p->restart = 0;
    memcpy(p->order, p->file + 952, 128);
    for(int i = 0; i < p->song_len; i++)
        if(p->order[i] + 1 > npat) npat = p->order[i] + 1;
    if(npat < 1) {
        mod_free(p);
        return NULL;
    }

    size_t pat_bytes = (size_t)npat * 1024u;
    if(1084u + pat_bytes > (size_t)length) {
        mod_free(p);
        return NULL;
    }
    p->patterns = p->file + 1084;

    const uint8_t *sp = p->file + 1084 + pat_bytes;
    const uint8_t *end = p->file + length;
    for(int i = 1; i <= 31; i++) {
        const uint8_t *hd = p->file + 20 + (i - 1) * 30;
        int words = be16(hd + 22);
        int ft = hd[24] & 0x0f;
        int vol = hd[25];
        int loop_w = be16(hd + 26);
        int loop_len_w = be16(hd + 28);
        size_t nbytes = (size_t)words * 2u;
        if(sp + nbytes > end) nbytes = (size_t)(end - sp);
        p->sample[i] = sp;
        p->sample_len[i] = (int)nbytes;
        p->sample_vol[i] = vol > 64 ? 64 : vol;
        p->sample_ft[i] = ft >= 8 ? ft - 16 : ft;
        p->sample_loop_start[i] = loop_w * 2;
        p->sample_loop_len[i] = loop_len_w > 1 ? loop_len_w * 2 : 0;
        if(p->sample_loop_start[i] > p->sample_len[i])
            p->sample_loop_start[i] = 0;
        if(p->sample_loop_start[i] + p->sample_loop_len[i] > p->sample_len[i])
            p->sample_loop_len[i] = p->sample_len[i] - p->sample_loop_start[i];
        sp += words * 2u;
        if(sp > end) sp = end;
    }

    p->speed = 6;
    p->tempo = 125;
    p->pending_order = -1;
    for(int c = 0; c < 4; c++) p->ch[c].vib_period = 0;
    return p;
}

void mod_free(mod_player_t *player)
{
    if(!player) return;
    free(player->file);
    free(player);
}

const char *mod_title(const mod_player_t *player)
{
    return player ? player->title : "";
}

int mod_song_length(const mod_player_t *player)
{
    return player ? player->song_len : 0;
}

int mod_order(const mod_player_t *player)
{
    return player ? player->order_pos : 0;
}

int mod_pattern(const mod_player_t *player)
{
    if(!player || player->order_pos < 0 || player->order_pos >= player->song_len)
        return 0;
    return player->order[player->order_pos];
}

int mod_row(const mod_player_t *player)
{
    return player ? player->row : 0;
}

void mod_render(mod_player_t *player, int16_t *interleaved, int frames, int rate)
{
    if(!player || !interleaved || frames <= 0 || rate <= 0) return;
    if(player->tempo < 32) player->tempo = 125;
    while(frames > 0) {
        if(player->samples_left <= 0) {
            player_tick(player);
            player->samples_left = rate * 5 / (player->tempo * 2);
            if(player->samples_left < 1) player->samples_left = 1;
        }
        int n = frames < player->samples_left ? frames : player->samples_left;
        for(int i = 0; i < n; i++) {
            mix_one(player, interleaved, rate);
            interleaved += 2;
        }
        player->samples_left -= n;
        frames -= n;
    }
}
