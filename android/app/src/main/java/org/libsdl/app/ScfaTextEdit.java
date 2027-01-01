package org.libsdl.app;

import android.content.Context;
import android.text.Editable;
import android.text.Selection;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

/**
 * Replacement for SDL's reused {@link SDLDummyEdit} that assigns a fresh view/field id per editing
 * session, declares explicit empty initial surrounding text/selection, ignores stale IME callbacks
 * after closing, and keeps {@link SDLInputConnection}'s internal editable buffer synchronized when
 * characters are deleted.
 */
public final class ScfaTextEdit extends SDLDummyEdit {
    private ScfaInputConnection currentIc;

    public ScfaTextEdit(Context context) {
        super(context);
        setId(View.generateViewId());
    }

    public void applyInputType(int inputType) {
        setInputType(inputType);
    }

    public void closeInput() {
        if (currentIc != null) {
            currentIc.closeAndClear();
            currentIc = null;
        }
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
        ScfaInputConnection conn = new ScfaInputConnection(this, true);
        currentIc = conn;
        ic = conn;

        outAttrs.inputType = input_type;
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI
                | EditorInfo.IME_FLAG_NO_FULLSCREEN
                | EditorInfo.IME_ACTION_DONE;
        outAttrs.initialSelStart = 0;
        outAttrs.initialSelEnd = 0;
        outAttrs.fieldId = getId();
        outAttrs.setInitialSurroundingText("");

        return conn;
    }

    private static final class ScfaInputConnection extends SDLInputConnection {
        private boolean closed;

        ScfaInputConnection(View targetView, boolean fullEditor) {
            super(targetView, fullEditor);
        }

        void closeAndClear() {
            closed = true;
            Editable content = getEditable();
            if (content != null) {
                content.clear();
            }
            mCommittedText = "";
        }

        private int cursorOffset(Editable content) {
            int selEnd = Selection.getSelectionEnd(content);
            if (selEnd < 0) {
                selEnd = content.length();
            }
            int selStart = Selection.getSelectionStart(content);
            if (selStart < 0) {
                selStart = selEnd;
            }
            return Math.min(selStart, selEnd);
        }

        private void deleteCharsBeforeCursor(int charCount) {
            Editable content = getEditable();
            if (content == null || content.length() == 0 || charCount <= 0) {
                return;
            }
            int cursor = cursorOffset(content);
            int start = Math.max(0, cursor - charCount);
            if (start < cursor) {
                content.delete(start, cursor);
            }
            mCommittedText = content.toString();
        }

        private void deleteCodePointsBeforeCursor(int codePointCount) {
            Editable content = getEditable();
            if (content == null || content.length() == 0 || codePointCount <= 0) {
                return;
            }
            int cursor = cursorOffset(content);
            int start = cursor;
            for (int i = 0; i < codePointCount && start > 0; i++) {
                start -= Character.charCount(Character.codePointBefore(content, start));
            }
            if (start < cursor) {
                content.delete(start, cursor);
            }
            mCommittedText = content.toString();
        }

        @Override
        public boolean commitText(CharSequence text, int newCursorPosition) {
            if (closed) {
                return false;
            }
            return super.commitText(text, newCursorPosition);
        }

        @Override
        public boolean setComposingText(CharSequence text, int newCursorPosition) {
            if (closed) {
                return false;
            }
            return super.setComposingText(text, newCursorPosition);
        }

        @Override
        public boolean deleteSurroundingText(int beforeLength, int afterLength) {
            if (closed) {
                return false;
            }
            if (beforeLength > 0 && afterLength == 0) {
                deleteCharsBeforeCursor(beforeLength);
                for (int i = 0; i < beforeLength; i++) {
                    nativeGenerateScancodeForUnichar('\b');
                }
                return true;
            }
            return super.deleteSurroundingText(beforeLength, afterLength);
        }

        @Override
        public boolean deleteSurroundingTextInCodePoints(int beforeLength, int afterLength) {
            if (closed) {
                return false;
            }
            if (beforeLength > 0 && afterLength == 0) {
                deleteCodePointsBeforeCursor(beforeLength);
                for (int i = 0; i < beforeLength; i++) {
                    nativeGenerateScancodeForUnichar('\b');
                }
                return true;
            }
            return super.deleteSurroundingTextInCodePoints(beforeLength, afterLength);
        }

        @Override
        public boolean sendKeyEvent(KeyEvent event) {
            if (closed) {
                return false;
            }
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getKeyCode() == KeyEvent.KEYCODE_DEL) {
                deleteCodePointsBeforeCursor(1);
            }
            return super.sendKeyEvent(event);
        }

        @Override
        public boolean finishComposingText() {
            if (closed) {
                return false;
            }
            return super.finishComposingText();
        }
    }
}
