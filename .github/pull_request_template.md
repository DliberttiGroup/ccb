<!-- One change per PR. Fill in every section; delete nothing. -->

## What

<!-- One line: what changes, and why. -->

## Tests

<!-- `ctest -L fast` result, plus the affected area, plus CI run link. -->
<!-- New behavior needs a test; a refactor needs the suite green before -->
<!-- and after, with no test weakened. -->

- [ ] Fast suite green locally (`ctest --test-dir build -L fast`)
- [ ] CI green (plain + sanitizer)

## Docs

<!-- Which doc changed, or `N/A` with a reason. One home per fact. -->

## Checklist

- [ ] No new warnings (`-Wall -Wextra -Werror -Wpedantic`)
- [ ] No nested ifs, max 3 indentation levels
- [ ] No test weakened, no behavior silently dropped
