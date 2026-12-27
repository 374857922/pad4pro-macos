#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the audio drivers' shared board description."""
from pathlib import Path
import sys
import tomllib

board = tomllib.loads(Path(sys.argv[1]).read_text())
lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', '#pragma once']
audio = board['audio']
for key in ('tlmm', 'smmu', 'smmu_size', 'link_slots', 'sample_rate', 'slot_width'):
    lines.append(f'#define ERHAI_AUDIO_{key.upper()} {audio[key]:#x}U')
# Only some boards have these: 0 is a TDM link, and the profile's own attenuation.
for key in ('i2s_line', 'amp_attenuation'):
    lines.append(f'#define ERHAI_AUDIO_{key.upper()} {audio.get(key, 0):#x}U')
def array(key, values):
    lines.append(f'static const unsigned {key}[] = {{' + ', '.join(hex(v) for v in values) + '};')
array('erhai_speaker_mix', audio['speaker_mix'])
array('erhai_speaker_route', [v for row in audio['speaker_route'] for v in row])
array('erhai_link_pins', audio['link_pins'])
array('erhai_i2c_pins', [p for pair in audio['i2c_pins'] for p in pair])
resets = audio.get('amp_reset_pins', [[None] * len(group) for group in audio['amp_channels']])
amps = [f'{{{bus}, {0x34 + n:#x}, {channel}, {"~0u" if reset is None else reset}}}'
        for bus, (channels, pins) in enumerate(zip(audio['amp_channels'], resets, strict=True))
        for n, (channel, reset) in enumerate(zip(channels, pins, strict=True))]
lines.append('static const struct { unsigned bus, address, channel, reset; } erhai_amps[] = {' + ', '.join(amps) + '};')
streams = []
for sid, mask in audio['pcm_stream_groups']:
    subset = mask
    while True:
        streams.append(sid | subset)
        if subset == 0:
            break
        subset = (subset - 1) & mask
array('erhai_audio_sids', sorted(set(streams)))
Path(sys.argv[2]).write_text('\n'.join(lines)+'\n')
