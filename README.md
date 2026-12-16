# OmaImage

A photo and image editor for [Omarchy](https://omarchy.org). Develop a RAW
photograph, remove a distraction or turn a picture into a cover. Keep the
photograph, lettering and artwork on separate layers in a PSD or PSB.

![OmaImage editing the Solstice cover, with the headline and photograph on separate layers](docs/screenshots/omaimage.jpg)

**Beta · Omarchy and Arch Linux · x86_64.** Work on copies of important
files while you try the Beta.

## Install

Choose the newest **OmaImage Beta** on the
[Releases page](https://github.com/28allday/omaimage/releases).
The package includes the editor and the [built-in AI models](#ai-models).
`pacman` installs the remaining dependencies.

**Moving from XCF?** Open your projects in the old editor first and export
a layered PSD and a flat PNG for each one. Keep the originals. This Beta
cannot open XCF files.

**Quick install** — Open a terminal (**Super+Enter** on Omarchy), paste the
command from the top of the Beta release notes and press **Enter**. It
downloads the package and checks the checksum. Enter your password when
asked and confirm the installation.

**Install by hand**

1. Under **Assets**, download the file ending in `-x86_64.pkg.tar.zst` to
   **Downloads**. Leave it compressed.
2. Move any older OmaImage packages out of Downloads so the command picks
   up just this one.
3. Open a terminal and run

   ```sh
   sudo pacman -U ~/Downloads/omaimage-*-x86_64.pkg.tar.zst
   ```

Open **OmaImage** from your launcher (**Super+Space** on Omarchy) or run
`omaimage`. If a dependency is too old, run `omarchy update` on Omarchy
or `sudo pacman -Syu` on standard Arch Linux, then try again.

## AI models

**You can start editing without downloading any models.** Choose **Continue
to Editor** on first launch. Select a subject, click or draw a box around an
object, remove it with **AI Fill**, extend a photo without a prompt or use
**AI Upscale**. These tools work offline without an account.

Three optional models add more. Install them from **Help → Local AI Setup**.

| Optional model | What it adds | How it is installed |
| --- | --- | --- |
| **FLUX.2 Klein 4B** | Generate, edit and extend pictures from a prompt | Omarchy AI recipe |
| **Z-Image Turbo** | Generate pictures from a prompt | Omarchy AI recipe |
| **SAM 3** | Select an object by describing it | Download with your own model access |

### Generate and edit with prompts: FLUX.2 Klein and Z-Image Turbo

These models run on your own graphics card and are installed as **Omarchy AI
recipes**. A recipe installs a model and the software it needs to run on your
hardware. Omarchy offers recipes for text, images, video and music. OmaImage
uses the **image recipes**. You need a compatible GPU.

**Install from OmaImage**

1. Open **Help → Local AI Setup** and find **Image generation**.
2. Choose **Install** beside **FLUX.2 Klein 4B** or **Z-Image Turbo**. The
   button shows the download size.
3. Omarchy's model manager downloads the model and its runtime. It may ask
   for permission to install system packages. You can keep editing.
4. Choose **Refresh** to check progress. When the model shows **Installed**,
   open **File → Generate Image**, **Filter → Edit with Prompt** or
   **Image → AI Extend**.

If no models are listed under **Image generation**, install the model manager
with `omarchy pkg add omarchy-local-ai`, choose **Automatic** in Performance
settings and choose **Refresh**.

**Install from the terminal**

| What you want to do | Command |
| --- | --- |
| See which recipes fit your computer | `omarchy models list` |
| Install and start the recommended image model | `omarchy models use best image` |
| Install and start a specific model | `omarchy models use RECIPE_ID` |
| Check which models are set up | `omarchy models status` |

Replace `RECIPE_ID` with an image recipe ID from the list, such as the one
beginning `flux2-klein-4b` or `z-image-turbo` that is offered for your
hardware. Once setup finishes, choose **Refresh** in **Local AI Setup**.

### Select an object by description: SAM 3

1. Open **Help → Local AI Setup** and choose **Set Up SAM 3 → Open SAM 3
   Page**. Sign in, review the model terms and request access.
2. Once approved, return to OmaImage. Use your saved login or choose **Create
   Read Token** and paste the token into the masked field in OmaImage.
3. Check the space shown for your computer. The model is 3.44 GB and its
   runtime needs extra space. Choose **Download and Install** and keep
   OmaImage open until it finishes.
4. Open **Select → Object** and try a description such as `red car`.

See the [Local AI Setup guide](https://www.omatools.org/omaimage/help/local-ai-setup/)
or run `omaimage ai list` to see which models are installed.

## Getting started

Try making a cover like the one above.

1. Press **Ctrl+O** and choose a photograph with room for a title.
2. Press **T**, click the picture and type your headline. Press **Ctrl+Enter**
   to finish.
3. Press **V** and drag the lettering into place. The photograph stays put.
4. Press **I** and click a colour in the photograph. Press **U**, choose
   **Rectangle** and draw a thin line beneath the headline.
5. Press **Ctrl+Shift+S** to save a PSD. Choose **File → Export As** to make
   a JPEG to share.

Watch [From photo to cover](https://www.omatools.org/omaimage/help/) or
choose from 23 short films in the guide. In the editor, press **F1** for
the current tool or **Ctrl+F** to search the manual.

## Edit and retouch

Switch between **Basic**, **Photography**, **Painting** and **Typography**
at the top of the window. They show different tools and panels for the same
document. Choose **Window → Reset Layout** to put the panels back.

Open a RAW file to adjust exposure, white balance and lens
corrections. Use a mask to brighten a face or darken a sky. Paint black on
a layer mask to hide part of a layer and white to bring it back.

To remove an object, draw around it with the Lasso and choose
**Edit → AI Fill**. Compare the result with the original before you apply it. The repair
goes on a new layer, so you can hide it to check the difference.

## Save and export

Keep a **PSD** or **PSB** as your working file. Use **Export As** for a
JPEG, PNG, WebP, TIFF or OpenEXR copy. If you open a layered file from
another editor, save a copy and check the type, masks and effects before
replacing the original.

## Use OmaImage with an agent

The package includes an [agent skill](skills/omaimage/SKILL.md). Open the
editor once, then start a new agent session and try
`$omaimage list my local AI tools`. Run `omaimage ai --help` for the
terminal commands.

## Useful keys

| Key | Action |
| --- | --- |
| `Ctrl+0` / `Ctrl+1` | Fit the picture / view at 100% |
| `V` / `C` | Move / crop |
| `B` / `[` / `]` | Paintbrush / smaller brush / larger brush |
| `Q` | Show or hide Quick Mask |
| `Ctrl+Shift+N` | Add a layer |
| `Ctrl+T` | Transform the selection or layer |
| `Ctrl+Z` / `Ctrl+Shift+Z` | Undo / redo |
| `Ctrl+S` / `Ctrl+Shift+S` | Save / Save As |
| `Ctrl+Alt+Shift+W` | Export As |

## Updating or removing

Close OmaImage and install the newer package the same way.

To remove OmaImage, run

```sh
sudo pacman -R omaimage
```

Your documents, settings and downloaded models stay on your computer.

## Feedback

Please [report a problem](https://github.com/28allday/omaimage/issues) with
the version shown by `pacman -Q omaimage`, the file format and the steps
that reproduce it. Only attach a picture if you are happy to share it.

<a id="licensing-and-credits"></a>

## Licence

OmaImage is free software under the [GNU General Public License, version 3
or later](LICENSE) (`GPL-3.0-or-later`). See [third-party licences and
credits](THIRD_PARTY.md) for the bundled libraries, icons and models.

This product includes DNG technology under license by Adobe.

[Build from source](BUILDING.md) · [User guide](https://www.omatools.org/omaimage/help/)
