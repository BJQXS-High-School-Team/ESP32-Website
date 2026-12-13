import { library as intelligentUiLibrary } from "@openuidev/intelligent-ui-library";
import { actions } from "./actions";
import { SearchImage } from "./components/search-image";

/**
 * @openuidev/intelligent-ui-library (the components and @functions a model
 * composes) plus what only this app can do: photos it finds for a query,
 * and copying to the clipboard.
 */
export const library = intelligentUiLibrary.extend({
  components: { add: [SearchImage] },
  actions: { add: actions },
});
