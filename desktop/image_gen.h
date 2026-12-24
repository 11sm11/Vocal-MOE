// Local image generation for the Windows app through stable-diffusion.cpp's command-line program
// (sd-cli.exe): Settings > Image generation keeps the settings and the model presets, the chat's
// /imagine command and the model's generate_image tool (tools_server.cpp) run it, and the images
// are saved in <data>/generated_images.
#pragma once

#include <nlohmann/json.hpp>

#include <mutex>
#include <string>
#include <vector>

namespace bmoe::desktop::images {

using nlohmann::ordered_json;
using json = nlohmann::ordered_json;

// One model preset: the files it loads and how it draws.
struct Profile {
    std::string diffusion;    // --diffusion-model: the image model (.gguf or .safetensors)
    std::string vae;          // --vae
    std::string text_encoder; // --llm
    int steps = 4;
    double cfg = 1.0;
    int width = 512;
    int height = 512;
    bool offload = true; // --offload-to-cpu --vae-tiling, for a card with little VRAM
};

struct Settings {
    bool enabled = false;
    std::string sd_cli;                    // sd-cli.exe (or sd.exe)
    std::string preset = "flux2-klein-4b"; // flux2-klein-4b, z-image-turbo or custom
    Profile flux2_klein_4b;
    Profile z_image_turbo;
    Profile custom;

    const Profile & active() const;
    Profile & active();
};

// The command line sd-cli is run with, argv[0] the program; a negative seed leaves it to sd-cli.
// With a reference_path (a local image file), sd-cli edits that image (-r) instead of drawing a new one.
std::vector<std::string> command_line(const Settings & s, const std::string & prompt, const std::string & output, long long seed,
                                      const std::string & reference_path = "");

struct Result {
    bool ok = false;
    std::string file;    // the saved image's file name, in the output folder
    std::string message; // what went wrong, when not ok
    double seconds = 0;
};

class ImageGen {
public:
    explicit ImageGen(std::string data_dir);

    json state() const;
    // Changes settings: {enabled, sdCli, preset, profiles: {<preset>: {diffusion, vae, textEncoder,
    // steps, cfg, width, height, offload}}}. Answers the new state; throws on a bad value.
    json set(const json & patch);

    bool enabled() const;

    // Runs sd-cli with the active preset; one image at a time. With a reference_path, it edits that
    // image (/edit) instead of drawing a new one.
    Result generate(const std::string & prompt, long long seed = -1, const std::string & reference_path = "");

    // The image /edit works from, as the chat or a client on the network names it in [b]:
    // referenceFile, a bare .png/.jpg/.jpeg/.webp file name in the output folder, or referenceImage,
    // a base64 data:image/... URL, which is written to a temporary file there. Answers the file's
    // path, "" when [b] names none; [temporary] is set when the file is to be removed afterwards
    // (remove_reference). Throws std::runtime_error with a message for a person on a bad reference.
    std::string reference(const json & b, std::string & temporary) const;
    static void remove_reference(const std::string & temporary);

    // A saved image as a data URL, for the chat; "" when there is no such image. The name is a bare
    // file name from this folder.
    std::string read(const std::string & name) const;

    // The /imagine images of a conversation, kept so they are shown again when it is opened:
    // [{id, file, prompt, after}], after being the item they follow ("" at the start).
    json chat_images(const std::string & conversation) const;
    json add_chat_image(const std::string & conversation, const std::string & file, const std::string & prompt,
                        const std::string & after);

    std::string output_dir() const;

private:
    Settings load_locked() const;
    json load_chat_locked() const;
    void save_chat_locked(const json & all) const;

    std::string data_dir_;
    mutable std::mutex m_;
    std::mutex run_; // one sd-cli at a time
};

} // namespace bmoe::desktop::images
