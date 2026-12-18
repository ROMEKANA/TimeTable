#ifndef EDITORSAVERESULT_H
#define EDITORSAVERESULT_H

namespace EditorSave
{
    enum class Result { Unchanged, Saved, InvalidInput, Error };
    enum class Action { Continue, HoldDraft, Abort };

    // 入力不足は閲覧モードへ移るときだけ保留できる。保存失敗時は操作を止める。
    constexpr Action actionFor(Result result)
    {
        switch (result)
        {
        case Result::Unchanged:
        case Result::Saved:
            return Action::Continue;
        case Result::InvalidInput:
            return Action::HoldDraft;
        case Result::Error:
            return Action::Abort;
        }
        return Action::Abort;
    }
}

#endif
