// Who is shown among the contributors GitHub lists: people, with a profile there. Bots and AI assistants are left out.
function q1People(list) {
  var assistant = /^(claude|copilot|codex|gemini|cursor|devin|deepseek|chatgpt|openai|anthropic|aider|windsurf|jules|web-flow)([-_]?(ai|agent|code|bot|swe-agent|code-assist))?$/i;
  return (Array.isArray(list) ? list : []).filter(function (c) {
    return c && c.type === 'User' && typeof c.login === 'string' && !/(\[bot\]|[-_]bot)$/i.test(c.login) && !assistant.test(c.login) &&
      String(c.html_url).indexOf('https://github.com/') === 0 && String(c.avatar_url).indexOf('https://avatars.githubusercontent.com/') === 0;
  }).map(function (c) {
    return { login: c.login, html_url: c.html_url, avatar_url: c.avatar_url, type: c.type, contributions: Number(c.contributions) || 0 };
  });
}
if (typeof module !== 'undefined') module.exports = q1People;
