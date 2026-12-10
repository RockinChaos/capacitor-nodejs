/*
 * Implements the bridge APIs between the native Java code and the Node.js engine.
 * Based on https://github.com/nodejs-mobile/nodejs-mobile-react-native/blob/main/android/src/main/cpp/rn-bridge.cpp
 */

#include <atomic>
#include <map>
#include <mutex>
#include <queue>
#include <string>
#include <utility>

#include "uv.h"
#include "node.h"
#include "bridge.h"
#include "node_api.h"

// Forward declarations
void FlushMessageQueue(uv_async_t* handle);

// Channel class
class Channel
{
private:
  v8::Isolate* isolate_ = nullptr;
  v8::Persistent<v8::Function> function_;
  uv_async_t uvHandleQueue_{};
  std::atomic<bool> initialized_ = false;
  std::mutex initializationMutex_;
  std::mutex queueMutex_;
  std::queue<std::string> messageQueue_;
  std::string name_;

public:
  explicit Channel(std::string name) : name_(std::move(name)) {};

  // Set up the channel's V8 data. This method can be called only once per channel.
  void setV8Function(v8::Isolate* isolate, v8::Local<v8::Function> func)
  {
    std::lock_guard<std::mutex> lock(initializationMutex_);
    if (initialized_.load(std::memory_order_acquire))
    {
      isolate->ThrowException(v8::Exception::TypeError(
        v8::String::NewFromUtf8(isolate, "Channel already exists.").ToLocalChecked()
      ));
      return;
    }

    const int status = uv_async_init(uv_default_loop(), &uvHandleQueue_, FlushMessageQueue);
    if (status != 0)
    {
      isolate->ThrowException(v8::Exception::Error(
        v8::String::NewFromUtf8(isolate, uv_strerror(status)).ToLocalChecked()
      ));
      return;
    }

    isolate_ = isolate;
    function_.Reset(isolate, func);
    uvHandleQueue_.data = this;
    initialized_.store(true, std::memory_order_release);
    uv_async_send(&uvHandleQueue_);
  };

  // Add a new message to the channel's queue and notify libuv to
  // call us back to do the actual message delivery.
  void queueMessage(std::string message)
  {
    {
      std::lock_guard<std::mutex> lock(queueMutex_);
      messageQueue_.push(std::move(message));
    }

    if (initialized_.load(std::memory_order_acquire))
      uv_async_send(&uvHandleQueue_);
  };

  // Deliver every queued message in one loop iteration. The queue is swapped out
  // under the lock, so the lock is never held while calling into JavaScript.
  void flushQueue()
  {
    std::queue<std::string> messages;
    {
      std::lock_guard<std::mutex> lock(queueMutex_);
      std::swap(messages, messageQueue_);
    }

    while (!messages.empty())
    {
      invokeNodeListener(messages.front());
      messages.pop();
    }
  };

  // Calls into Node to execute the registered Node listener.
  // This method is always executed on the main libuv loop thread.
  void invokeNodeListener(const std::string& message)
  {
    v8::HandleScope scope(isolate_);

    v8::Local<v8::Function> nodeFunction = v8::Local<v8::Function>::New(isolate_, function_);
    v8::Local<v8::Value> global = isolate_->GetCurrentContext()->Global();

    v8::Local<v8::String> channelName = v8::String::NewFromUtf8(isolate_, name_.c_str(), v8::NewStringType::kNormal).ToLocalChecked();
    v8::Local<v8::String> channelMessage = v8::String::NewFromUtf8(isolate_, message.c_str(), v8::NewStringType::kNormal).ToLocalChecked();

    const int argc = 2;
    v8::Local<v8::Value> argv[argc] = { channelName, channelMessage };

    (void)nodeFunction->Call(isolate_->GetCurrentContext(), global, argc, argv);
  };
};

// Flush the specific channel queue
void FlushMessageQueue(uv_async_t* handle)
{
  auto channel = (Channel*)handle->data;
  channel->flushQueue();
}

// Global variables
std::mutex channelsMutex;
std::map<std::string, Channel*> channels;

callbackFunction sendMessageToNative = nullptr;

/*
 * Called by the native Java code to register the callback
 * that receives the messages sent from Node.
 */
void RegisterCallback(callbackFunction function)
{
  sendMessageToNative = function;
}

// Return an existing channel or create a new one if it doesn't exist already.
Channel* GetOrCreateChannel(const std::string& channelName)
{
  std::lock_guard<std::mutex> lock(channelsMutex);
  auto it = channels.find(channelName);
  if (it != channels.end())
    return it->second;

  auto channel = new Channel(channelName);
  channels.emplace(channelName, channel);
  return channel;
}

// This method is the public API called by the native Java code
void SendMessageToNode(const char* channelName, const char* channelMessage)
{
  Channel* channel = GetOrCreateChannel(std::string(channelName));
  channel->queueMessage(std::string(channelMessage));
}

// Send a message to the native Java code
void Method_SendMessage(const v8::FunctionCallbackInfo<v8::Value>& args)
{
  v8::Isolate* isolate = args.GetIsolate();
  if (args.Length() != 2)
  {
    isolate->ThrowException(v8::Exception::TypeError(
      v8::String::NewFromUtf8(isolate, "Wrong number of arguments.").ToLocalChecked()
    ));
    return;
  }

  v8::String::Utf8Value channelName(isolate, args[0]);
  v8::String::Utf8Value channelMessage(isolate, args[1]);
  if (!*channelName || !*channelMessage)
    return;

  std::string channelNameStr(*channelName);
  std::string channelMessageStr(*channelMessage);

  if (sendMessageToNative)
    sendMessageToNative(channelNameStr.c_str(), channelMessageStr.c_str());
}

// Register a channel and its listener
void Method_RegisterChannel(const v8::FunctionCallbackInfo<v8::Value>& args)
{
  v8::Isolate* isolate = args.GetIsolate();
  if (args.Length() != 2)
  {
    isolate->ThrowException(v8::Exception::TypeError(
      v8::String::NewFromUtf8(isolate, "Wrong number of arguments.").ToLocalChecked()
    ));
    return;
  }

  v8::String::Utf8Value channelName(isolate, args[0]);
  if (!*channelName)
    return;

  std::string channelNameStr(*channelName);

  if (!args[1]->IsFunction())
  {
    isolate->ThrowException(v8::Exception::TypeError(
      v8::String::NewFromUtf8(isolate, "Expected a function.").ToLocalChecked()
    ));
    return;
  }

  v8::Local<v8::Function> listener = v8::Local<v8::Function>::Cast(args[1]);

  Channel* channel = GetOrCreateChannel(channelNameStr);
  channel->setV8Function(isolate, listener);
}

void Init(v8::Local<v8::Object> exports)
{
  NODE_SET_METHOD(exports, "emit", Method_SendMessage);
  NODE_SET_METHOD(exports, "registerChannel", Method_RegisterChannel);
}

// Register the bridge to the native Java code at libnode startup
NODE_MODULE_LINKED(nativeBridge, Init)
