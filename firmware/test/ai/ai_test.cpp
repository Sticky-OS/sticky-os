// ai_service.h: OpenAI or OpenRouter, by the key; the models asked for; the errors told apart.
#include <stdio.h>

#include "ai_service.h"

static int checks, failed;
#define CHECK(x) (checks++, (x) ? (void)0 : (void)(failed++, printf("line %d: %s\n", __LINE__, #x)))

int main() {
  // The key says which service it is.
  CHECK(aiKeyIsOpenRouter("sk-or-v1-0123"));
  CHECK(!aiKeyIsOpenRouter("sk-proj-0123"));
  CHECK(!aiKeyIsOpenRouter("sk-0123"));
  CHECK(!aiKeyIsOpenRouter("sk-or"));
  CHECK(!aiKeyIsOpenRouter(""));
  CHECK(!aiKeyIsOpenRouter(nullptr));
  CHECK(std::string(aiBase(false)) + "/v1/responses" == "https://api.openai.com/v1/responses");
  CHECK(std::string(aiBase(true)) + "/v1/responses" == "https://openrouter.ai/api/v1/responses");

  // OpenAI: the setting as it is, set or not, as before.
  CHECK(aiModel(false, "gpt-5-mini", false, OPENROUTER_AI_MODEL) == "gpt-5-mini");
  CHECK(aiModel(false, "gpt-4.1", true, OPENROUTER_AI_MODEL) == "gpt-4.1");
  // OpenRouter: its own defaults until a model is chosen, not OpenAI's.
  CHECK(aiModel(true, "gpt-5-mini", false, OPENROUTER_AI_MODEL) == OPENROUTER_AI_MODEL);
  CHECK(aiModel(true, "gpt-4o-mini-transcribe", false, OPENROUTER_STT_MODEL) == OPENROUTER_STT_MODEL);
  CHECK(aiModel(true, "", true, OPENROUTER_AI_MODEL) == OPENROUTER_AI_MODEL);
  CHECK(aiModel(true, "z-ai/glm-5.3:free", true, OPENROUTER_AI_MODEL) == "z-ai/glm-5.3:free");
  CHECK(aiModel(true, "gpt-5-mini", true, OPENROUTER_AI_MODEL) == "openai/gpt-5-mini");
  CHECK(std::string(OPENROUTER_STT_MODEL).find(":free") != std::string::npos);

  // One model or several, tried in turn: the default is a free one, then a paid one.
  typedef std::vector<std::string> Names;
  CHECK((aiModels("gpt-5-mini") == Names{"gpt-5-mini"}));
  CHECK((aiModels("a/b:free, c/d ,,e/f") == Names{"a/b:free", "c/d", "e/f"}));
  CHECK(aiModels("").empty());
  CHECK(aiModels(" , ").empty());
  Names names = aiModels(OPENROUTER_AI_MODEL);
  CHECK(names.size() == 2 && names[0].find(":free") != std::string::npos && names[1].find('/') != std::string::npos);
  CHECK(strlen(OPENROUTER_AI_MODEL) <= 64);  // notes.ai_model's longest

  // The effort field, not for the models that refuse it.
  CHECK(aiReasons("gpt-5-mini"));
  CHECK(!aiReasons("gpt-4.1-mini"));
  CHECK(!aiReasons("gpt-3.5-turbo"));
  CHECK(aiReasons("openai/gpt-5-mini"));
  CHECK(!aiReasons("openai/gpt-4o"));
  CHECK(aiReasons(OPENROUTER_AI_MODEL));

  // What was said, without a model's marks.
  CHECK(aiHeard("Buy milk.") == "Buy milk.");
  CHECK(aiHeard("Call Ana [work]") == "Call Ana [work]");
  CHECK(aiHeard("<|speaker:0|> [composed] Buy milk.") == "Buy milk.");
  CHECK(aiHeard("<|speaker:0|> Buy milk. <|speaker:1|> [laughing] And bread.") == "Buy milk. And bread.");
  CHECK(aiHeard("<|speaker:0|>") == "");
  CHECK(aiHeard("<| never closed [nor this") == "<| never closed [nor this");

  // What went wrong.
  CHECK(aiFailure(429, "{\"error\":{\"code\":\"insufficient_quota\"}}") == AI_FAIL_CREDIT);
  CHECK(aiFailure(402, "{\"error\":{\"message\":\"Insufficient credits\",\"code\":402}}") == AI_FAIL_CREDIT);
  CHECK(aiFailure(401, "") == AI_FAIL_KEY);
  CHECK(aiFailure(400, "{\"error\":{\"code\":\"invalid_api_key\"}}") == AI_FAIL_KEY);
  CHECK(aiFailure(404, "{\"error\":{\"code\":\"model_not_found\"}}") == AI_FAIL_MODEL);
  CHECK(aiFailure(400, "{\"error\":{\"message\":\"x/y is not a valid model ID\",\"code\":400}}") == AI_FAIL_MODEL);
  CHECK(aiFailure(404, "{\"error\":{\"message\":\"No endpoints found for x/y:free.\",\"code\":404}}") == AI_FAIL_MODEL);
  CHECK(aiFailure(404, "{\"error\":{\"message\":\"0 endpoints out of 1 requested are available matching your guardrail "
                       "restrictions and data policy.\",\"code\":404}}") == AI_FAIL_PRIVACY);
  CHECK(aiFailure(404, "{\"error\":{\"message\":\"No endpoints found matching your data policy\",\"code\":404}}") == AI_FAIL_PRIVACY);
  // Speech to text on OpenRouter, an account with less than $0.50: not "out of credit" in general.
  CHECK(aiFailure(402, "{\"error\":{\"message\":\"This request requires at least $0.50 in balance for audio. To increase, visit "
                       "https://openrouter.ai/settings/credits\",\"code\":402}}") == AI_FAIL_VOICE_CREDIT);
  CHECK(aiFailure(402, "{\"error\":{\"message\":\"Insufficient credits\",\"code\":402}}") == AI_FAIL_CREDIT);
  CHECK(aiFailure(429, "{\"error\":{\"message\":\"Rate limit exceeded: free-models-per-day\",\"code\":429}}") == AI_FAIL_OTHER);
  CHECK(aiFailure(503, "") == AI_FAIL_OTHER);

  printf("ai: %d checks, %d failed\n", checks, failed);
  return failed ? 1 : 0;
}
