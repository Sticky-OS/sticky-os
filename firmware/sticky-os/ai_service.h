// Which AI service the board's key belongs to, and what that changes in a
// request. OpenRouter (openrouter.ai) takes the same requests as OpenAI at
// another address, names its models maker/model, and has free ones. Plain
// C++, no Arduino: tested on the computer by firmware/test/ai/run.sh.
#pragma once
#include <string.h>
#include <string>
#include <vector>

// What each setting means on OpenRouter while it isn't set. The first is two
// models: the newest free GLM, and when that's busy (free ones often are) a
// cheap one that writes well in all the board's languages.
static const char *const OPENROUTER_AI_MODEL = "~z-ai/glm-latest:free,openai/gpt-6-luna";
static const char *const OPENROUTER_STT_MODEL = "fish-audio/transcribe-2-pro:free";

// OpenRouter's keys start with sk-or-, OpenAI's with sk- and something else.
inline bool aiKeyIsOpenRouter(const char *key) { return key && !strncmp(key, "sk-or-", 6); }

// The address the requests' paths (/v1/...) go after.
inline const char *aiBase(bool openRouter) { return openRouter ? "https://openrouter.ai/api" : "https://api.openai.com"; }

// The model to ask for. `value` is the setting (OpenAI's default when it
// isn't set), `chosen` whether someone set it. On OpenRouter a name with no
// maker is one of OpenAI's.
inline std::string aiModel(bool openRouter, const char *value, bool chosen, const char *openRouterDefault) {
  if (!openRouter) return value;
  if (!chosen || !*value) return openRouterDefault;
  return strchr(value, '/') ? std::string(value) : std::string("openai/") + value;
}

// The models in a setting: one, or on OpenRouter several with commas between
// them, each tried when the one before can't answer.
inline std::vector<std::string> aiModels(const std::string &model) {
  std::vector<std::string> out;
  for (size_t at = 0; at <= model.size();) {
    size_t end = model.find(',', at);
    if (end == std::string::npos) end = model.size();
    size_t from = model.find_first_not_of(' ', at), to = model.find_last_not_of(' ', end ? end - 1 : 0);
    if (from < end) out.push_back(model.substr(from, to - from + 1));
    at = end + 1;
  }
  return out;
}

// Reasoning models take an effort; OpenAI's older GPT-4 and 3.5 ones refuse the field.
inline bool aiReasons(const std::string &model) {
  size_t at = model.compare(0, 7, "openai/") ? 0 : 7;
  return model.compare(at, 5, "gpt-4") && model.compare(at, 5, "gpt-3");
}

// What was said, without the marks some speech-to-text models put in it:
// "<|speaker:0|> [composed] Buy milk" is "Buy milk". Square brackets are only
// taken out of a reply that has such marks.
inline std::string aiHeard(const std::string &text) {
  if (text.find("<|") == std::string::npos) return text;
  std::string out;
  for (size_t i = 0; i < text.size();) {
    bool mark = !text.compare(i, 2, "<|");
    size_t end = mark ? text.find("|>", i + 2) : text[i] == '[' ? text.find(']', i) : std::string::npos;
    if (end != std::string::npos) {
      i = end + (mark ? 2 : 1);
      while (i < text.size() && text[i] == ' ') i++;
    } else {
      out += text[i++];
    }
  }
  return out;
}

// Why a request failed, when the reply says: the two services word it differently.
enum AiFailure { AI_FAIL_OTHER, AI_FAIL_CREDIT, AI_FAIL_KEY, AI_FAIL_MODEL, AI_FAIL_PRIVACY, AI_FAIL_VOICE_CREDIT };
inline AiFailure aiFailure(int code, const char *reply) {
  auto has = [&](const char *what) { return strstr(reply, what) != nullptr; };
  // OpenRouter: speech to text wants some credit on the account, even with a free model.
  if (has("balance for audio")) return AI_FAIL_VOICE_CREDIT;
  if (code == 402 || has("insufficient_quota")) return AI_FAIL_CREDIT;
  if (code == 401 || has("expired") || has("invalid_api_key")) return AI_FAIL_KEY;
  // OpenRouter: who serves the model may keep or train on what's sent, and the account doesn't allow that.
  if (has("data policy")) return AI_FAIL_PRIVACY;
  if (has("model_not_found") || has("does not exist")                        // OpenAI
      || has("not a valid model ID") || has("No endpoints found"))          // OpenRouter
    return AI_FAIL_MODEL;
  return AI_FAIL_OTHER;
}
