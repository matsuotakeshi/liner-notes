#!/usr/bin/env bash
# Shared by the per-OS collectors and final Release Set verification.

require_current_main() {
  if [[ ! "$SOURCE_SHA" =~ ^[0-9a-f]{40}$ ]]; then
    echo "::error::A full lowercase SHA is required"
    exit 1
  fi
  if [[ "$GITHUB_SHA" != "$SOURCE_SHA" || "$(git rev-parse HEAD)" != "$SOURCE_SHA" ]]; then
    echo "::error::Only the exact current main HEAD can be audited"
    exit 1
  fi
  local current_main
  current_main="$(gh api "repos/$GITHUB_REPOSITORY/git/ref/heads/main" --jq '.object.sha')"
  if [[ "$current_main" != "$SOURCE_SHA" ]]; then
    echo "::error::Main has moved since this verification was started"
    exit 1
  fi
}

latest_platform_run() {
  local workflow="$1" title="${2:-}"
  gh api "repos/$GITHUB_REPOSITORY/actions/workflows/$workflow/runs?head_sha=$SOURCE_SHA&per_page=100" |
    jq -r --arg sha "$SOURCE_SHA" --arg title "$title" '
      [.workflow_runs[] | select(
        .head_sha == $sha and .head_branch == "main" and
        ($title == "" or .display_title == $title) and
        (.event == "push" or .event == "workflow_dispatch")
      )] | sort_by(.run_number, .run_attempt) | last |
      if . == null then "none pending 0"
      else "\(.id) \(.conclusion // .status) \(.run_attempt)" end
    '
}

fetch_platform() {
  local platform="$1" workflow="$2" artifact="$3" title="${4:-}"
  local record run_id result run_attempt poll
  # A successful FreeBSD main-push package job triggers this check.
  # The other independent package jobs may still be finishing.
  # Poll with a bounded timeout; fail closed.
  for poll in {1..60}; do
    record="$(latest_platform_run "$workflow" "$title")"
    read -r run_id result run_attempt <<< "$record"
    case "$result" in
      success) break ;;
      failure|cancelled|timed_out|action_required|skipped)
        echo "::error::$platform CI run $run_id ended with $result"
        return 1 ;;
      queued|pending|waiting|in_progress)
        echo "$platform CI run $run_id is $result (poll $poll/60)" ;;
      *)
        echo "$platform CI run not available yet (poll $poll/60)" ;;
    esac
    sleep 10
  done
  if [[ ! "$run_id" =~ ^[0-9]+$ || "$result" != success || ! "$run_attempt" =~ ^[0-9]+$ ]]; then
    echo "::error::No successful main CI for $platform at $SOURCE_SHA"
    return 1
  fi
  mkdir -p "candidates/$platform"
  gh run download "$run_id" --name "$artifact" --dir "candidates/$platform"
  fetched_run_id="$run_id"
  fetched_run_attempt="$run_attempt"
  echo "$platform source=$SOURCE_SHA run=$run_id"
  printf '%s %s https://github.com/%s/actions/runs/%s\n' \
    "$platform" "$SOURCE_SHA" "$GITHUB_REPOSITORY" "$run_id" >> "${RELEASE_SOURCES:-RELEASE-SOURCES.txt}"
}
