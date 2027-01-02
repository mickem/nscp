// SPDX-FileCopyrightText: 2013 Grégoire Passault
// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: MIT

#pragma once

#include "dll_defines.hpp"
#ifdef WIN32
#pragma warning(disable : 4251)
#endif

#include <map>
#include <string>

#define HTTP_OK 200
#define HTTP_NOT_MODIFIED 304
#define HTTP_BAD_REQUEST 400
#define HTTP_NOT_FOUND 404
#define HTTP_FORBIDDEN 403
#define HTTP_PAYLOAD_TOO_LARGE 413
#define HTTP_SERVER_ERROR 500
#define HTTP_SERVICE_UNAVAILABLE 503

#define REASON_OK "OK"
#define REASON_NOT_MODIFIED "Not Modified"
#define REASON_SERVER_ERROR "Error"
#define REASON_NOT_FOUND "Not Found"
#define REASON_BAD_REQUEST "Bad Request"
#define REASON_PAYLOAD_TOO_LARGE "Payload Too Large"
#define REASON_SERVICE_UNAVAILABLE "Service Unavailable"
#define REASON_FORBIDDEN "Forbidden"

#define HTTP_HDR_AUTH "Authorization"
#define HTTP_HDR_AUTH_LC "authorization"
/**
 * A response to a request
 */
namespace Mongoose {

// The reason phrase that goes with a status code, for every status the web
// server answers with. One table rather than a string at each call: a
// controller says `setCode(409)` and the phrase cannot drift from the code.
// 500 keeps the short "Error" this server has always sent. A code that is not
// listed gets the phrase of its class, which is all a client may rely on.
inline const char *reason_for(const int status) {
  switch (status) {
    case HTTP_OK:
      return REASON_OK;
    case 202:
      return "Accepted";
    case 204:
      return "No Content";
    case HTTP_NOT_MODIFIED:
      return REASON_NOT_MODIFIED;
    case HTTP_BAD_REQUEST:
      return REASON_BAD_REQUEST;
    case 401:
      return "Unauthorized";
    case HTTP_FORBIDDEN:
      return REASON_FORBIDDEN;
    case HTTP_NOT_FOUND:
      return REASON_NOT_FOUND;
    case 405:
      return "Method Not Allowed";
    case 409:
      return "Conflict";
    case 410:
      return "Gone";
    case HTTP_PAYLOAD_TOO_LARGE:
      return REASON_PAYLOAD_TOO_LARGE;
    case 429:
      return "Too Many Requests";
    case HTTP_SERVER_ERROR:
      return REASON_SERVER_ERROR;
    case 502:
      return "Bad Gateway";
    case HTTP_SERVICE_UNAVAILABLE:
      return REASON_SERVICE_UNAVAILABLE;
    case 504:
      return "Gateway Timeout";
    default:
      if (status >= 500) return REASON_SERVER_ERROR;
      if (status >= 400) return REASON_BAD_REQUEST;
      if (status >= 300) return "Redirect";
      return REASON_OK;
  }
}

class NSCP_MONGOOSE_EXPORT Response {
 public:
  Response();
  virtual ~Response() = default;

  /**
   * Test if the given header is present
   *
   * @param key the header key
   *
   * @return bool true if the header is set
   */
  virtual bool hasHeader(std::string key);

  /**
   * Sets the header
   *
   * @param key the header key
   *
   * @param value the header value
   */
  virtual void setHeader(std::string key, std::string value);

  /**
   * Gets the response body
   *
   * @return string the response body
   */
  virtual std::string getBody() = 0;

  /**
   * Per-cookie attributes serialized into Set-Cookie. `secure` is honored
   * only when the connection is TLS — the writer skips it otherwise so a
   * cookie set on http:// still reaches the client. `same_site` is emitted
   * verbatim when non-empty; use "Strict", "Lax" or "None".
   */
  struct cookie_attrs {
    bool http_only = true;
    bool secure = true;
    std::string same_site = "Strict";
    std::string path = "/";
    int max_age = -1;
  };

  /**
   * Sets the cookie, note that you can only define one cookie by request
   * for now
   *
   * @param key the key of the cookie
   * @param value value the cookie value
   */
  virtual void setCookie(std::string key, std::string value);
  virtual void setCookie(std::string key, std::string value, cookie_attrs attrs);

  /**
   * Sets the response code
   */
  virtual void setCode(int code_, std::string reason_);
  /**
   * Sets the response code, with the reason phrase that belongs to it
   * (reason_for).
   */
  void setCode(const int code_) { setCode(code_, reason_for(code_)); }

  virtual void setCodeOk();
  const std::string& get_reason() const { return reason; }
  /**
   * Get a cookie from the cookie list.
   * @param key the key of the cookie
   */
  virtual std::string getCookie(std::string key) const;

  /**
   * Request-scoped state that is never serialized.
   *
   * The session layer records who authenticated, and the token when one was
   * issued, so the permission check and the login routes can read it back on
   * the way out. That used to ride in the cookie map, which meant every
   * authenticated response carried a Set-Cookie for a session credential no
   * request path ever reads back - the token stored twice, and a cookie that
   * looks like a working session mechanism to whoever reads the code next.
   */
  virtual void setContext(std::string key, std::string value);
  virtual std::string getContext(std::string key) const;

  typedef std::map<std::string, std::string> header_type;
  typedef std::map<std::string, std::pair<std::string, cookie_attrs>> cookie_type;

  virtual int get_response_code() const = 0;

  header_type& get_headers() { return headers; }
  cookie_type& get_cookies() { return cookies; }
  int getCode() const { return code; }

 private:
  int code;
  std::string reason;
  header_type headers;
  cookie_type cookies;
  std::map<std::string, std::string> context;
};
}  // namespace Mongoose
