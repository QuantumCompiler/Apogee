#pragma once

#include <filesystem>
#include <string>

#include "modelstore/gguf_inspect.h"

/// Whether a stored model is a base (pretrained) model (APG-28): a fact read
/// from its files -- no chat template in them -- never a guess from its name.
/// The one predicate the backends' `ModelBehavior::base_model`, `models list`,
/// the pull and conversion notes and the registering doors all ask, so a
/// model one of them calls a base model every one does.
namespace apogee::models {

/// Whether the model directory `dir` -- a SafeTensors snapshot or an MLX
/// model -- ships a chat template: `chat_template.jinja`,
/// `chat_template.json`, or a non-empty `chat_template` in
/// `tokenizer_config.json`. Never throws: an unreadable file says none.
[[nodiscard]] bool directory_has_chat_template(const std::filesystem::path& dir);

/// A GGUF header's answer: one that parsed, carries no
/// `tokenizer.chat_template`, and is neither a projector nor a model that
/// embeds (`pools`). A header that did not parse says nothing: false, the
/// permissive unknown.
[[nodiscard]] bool is_base_model(const GgufInfo& info) noexcept;

/// The model at `path`'s answer: a GGUF file by its header; a directory with
/// a `config.json` of a kind that chats (`read_mlx_kind`: a chat or vision
/// model -- never an embedding model, a drafter, a video or voice model) by
/// its chat template. Anything else, and anything unreadable, is false.
[[nodiscard]] bool is_base_model(const std::filesystem::path& path);

/// The repository a model in the store most likely came from, read off the
/// store's own layout (`<owner--repo>/<format>/<id>[/<file>]`,
/// `repo_from_directory_name`): `google/gemma-4-12B` for a GGUF or an MLX
/// directory converted from it. Empty for a path outside that layout. What a
/// base model's words name its instruction-tuned release's candidates by,
/// where nothing has asked the hub.
[[nodiscard]] std::string stored_repo(const std::filesystem::path& path);

}  // namespace apogee::models
