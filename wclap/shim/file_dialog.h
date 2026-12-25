// The editor's file dialogs, asynchronous: a web page cannot wait for one. The callback does not run if the user cancels
// or the component is gone by then.

#pragma once

#include "JuceHeader.h"

namespace file_dialog {

inline void launch(Component* owner, const String& title, File start, const String& filters, int flags,
                   std::function<void(const File&)> callback) {
  static std::unique_ptr<FileChooser> chooser;
  chooser = std::make_unique<FileChooser>(title, start, filters);
  chooser->launchAsync(flags, [owner = Component::SafePointer<Component>(owner), callback](const FileChooser& result) {
    File file = result.getResult();
    if (owner != nullptr && file != File())
      callback(file);
  });
}

} // namespace file_dialog

inline void browseForFileToOpen(Component* owner, const String& title, const File& start, const String& filters,
                                std::function<void(const File&)> callback) {
  file_dialog::launch(owner, title, start, filters, FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                      [callback = std::move(callback)](const File& file) {
                        if (file.existsAsFile())
                          callback(file);
                      });
}

/** getSiblingFile() and withFileExtension() take a name that starts with "~" for an absolute path. */
inline File withExtension(const File& directory, const String& name, const String& extension) {
  String stem = name.contains(".") ? name.upToLastOccurrenceOf(".", false, false) : name;
  return directory.getChildFile("./" + stem + "." + extension);
}

/** The file has the extension, whatever the user typed. */
inline void browseForFileToSave(Component* owner, const String& title, const File& start, const String& extension,
                                std::function<void(const File&)> callback) {
  File suggestion = start;
  if (start != File())
    suggestion = withExtension(start.getParentDirectory(), File::createLegalFileName(start.getFileName()), extension);
  file_dialog::launch(owner, title, suggestion, "*." + extension,
                      FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles |
                          FileBrowserComponent::warnAboutOverwriting,
                      [callback = std::move(callback), extension](const File& file) {
                        callback(withExtension(file.getParentDirectory(), file.getFileName(), extension));
                      });
}

inline void browseForFolder(Component* owner, const String& title, std::function<void(const File&)> callback) {
  file_dialog::launch(owner, title, File(), "*",
                      FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, std::move(callback));
}
