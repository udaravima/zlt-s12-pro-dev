# The voice clips (`*.sln`)

Voice: `af_heart`

They were made on a PC with a text-to-speech model. No person was recorded for this project.

## Model

- Kokoro-82M v1.0, by hexgrad on Hugging Face: <https://huggingface.co/hexgrad/Kokoro-82M>
- Licence: Apache 2.0 (<https://www.apache.org/licenses/LICENSE-2.0>). The model repository, which holds the voice files too, is tagged `apache-2.0`.
- Revision of the model repository: `f3ff3571791e39611d31c381e3a41a3af07b4987` (pinned in `make_voice.py`)
- SHA256 of `kokoro-v1_0.pth`: `496dba118d1a58f5f3db2efc88dbdc216e0483fc89fe6e47ee1f2c53f18ad1e4`
  (the file used here matches the one on the model card).

The model card says: "With Apache-licensed weights, Kokoro can be deployed anywhere from production environments to personal projects."

## How the clips were made

`make_voice.py` speaks the words of `clips.txt` with kokoro 0.9.4 at speed 0.95 (24 kHz), and sox makes phone sound of it: 8000 Hz, 300 to 3400 Hz, 16-bit mono, no header. Short clips (numbers, joining words, sentence openings) are cut out of longer sentences with the model's word times. All clips are set to the same speech level. "PIN" is spoken as "pin", "4G" as "four gee".

## Training data under Creative Commons

The model card says: "The following CC BY audio was part of the dataset used to train Kokoro v1.0."

| Audio data | Duration used | Licence |
| --- | --- | --- |
| [Koniwa](https://github.com/koniwa/koniwa) `tnc` | <1h | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/deed.ja) |
| [SIWIS](https://datashare.ed.ac.uk/handle/10283/2353) | <11h | [CC BY 4.0](https://datashare.ed.ac.uk/bitstream/handle/10283/2353/license_text) |
