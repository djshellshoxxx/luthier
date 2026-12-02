# Usage guide

## Play a phrase

1. Start the standalone application, or insert Luthier on an instrument track and route MIDI to the track.
2. In Easy mode, pick a guitar and a style, then press **Audition**. Play a note from a MIDI keyboard or draw one in the piano roll.
3. Hold a chord and turn **Drive** to hear the amplifier respond. Turn **Space** to hear more of the room. The fretboard shows which strings are ringing.
4. Save the sound from **File → Save As**. A preset stores the instrument settings. To keep the notes you played, record the MIDI onto your track.

![Easy mode in the published Luthier Pro Beta 3 standalone](https://raw.githubusercontent.com/djshellshoxxx/luthier/master/docs/assets/instrument-easy.png)

In a source build, stopping or switching **Audition** phrases releases only the notes the phrase started. If the host’s MIDI buffer is full, Luthier retries those releases when space becomes available.

## Try the Four-Stage Phaser

Open the pedalboard from the header, or press **Ctrl+Shift+B** (**Cmd+Shift+B** on macOS). Switch on the board, select **+ Add → Four-Stage Phaser** and engage its footswitch. Keep a chord ringing while you adjust **Speed** and **Sweep Depth**. Bypass the pedal to compare the dry chord. The new-slot catalogue offers the phaser in Beta 3. [Pedalboard operations](https://github.com/djshellshoxxx/luthier/blob/master/docs/PEDALBOARD.md)

## Shape the instrument in Pro

Open **Workshop**, move a pickup and play the same phrase again. Its position changes the harmonic response along the string. Save the variation as a new preset so you can recall both sounds. [Guitar Workshop](Guitar-Workshop.md) · [Preset guide](Presets.md)

![Workshop in the published Luthier Pro Beta 3 standalone](https://raw.githubusercontent.com/djshellshoxxx/luthier/master/docs/assets/instrument-workshop.png)

## Use the keyboard in a source build

On `master`, Tab through text buttons to see which one has focus. In a tall Advanced column, Tab to **Scroll up** or **Scroll down** and press Enter to page through the controls. When you preview a note from the keyboard or fretboard, a host callback with no audio samples preserves both the press and release for the next audio block. Restarting the audio engine clears old previews.

## Save a session take

In the practice drawer’s **SESSION** tab, turn on **SESSION RECORDER**, play a phrase and click **Save last take**. With auto-save on stop enabled, turning off the recorder also saves a take. Click **Open folder** to find the files in `Documents/Luthier/Sessions`.

In a source build, each save gets a timestamp and a UUID. When you capture both audio and MIDI, the `.wav` and `.mid` files share the same name before the extension. Use the UUID to match the files if you save several takes in the same second.

## Export a tune with the Jam band

In a Pro source build, enable the band in the **JAM** tab, then select MIDI and **Include Jam band** in Tune Builder’s export dialog. If storage fills up while writing the drum or bass tracks, the previous MIDI file stays intact. If the band is unavailable, the dialog saves the base tune and explains why it omitted the band tracks.

## Render a file from the command line

Build the `LuthierRender` target and run the executable from its build-output directory. This example uses a built-in audition phrase and needs no input file.

```bash
./LuthierRender --audition "Major Scale" --out scale.wav
```

For your own MIDI file, run `./LuthierRender --midi riff.mid --out riff.wav`. In a source build, if storage fills up partway through a WAV, AIFF or FLAC export, the previous file stays intact. Free some space and rerun the export to the same path.

To identify a score, use `./LuthierRender --inspect score.gp`. The reported format comes from the reader that succeeded, even if the filename extension is misleading. Run `./LuthierRender --list-formats` to see which formats you can import and which you can export. [Renderer reference](https://github.com/djshellshoxxx/luthier/blob/master/spec/cli-tools.md)

[Repository](https://github.com/djshellshoxxx/luthier) · [Circuit Drift Labs](https://djshellshoxxx.github.io/circuitdriftlabs/)
